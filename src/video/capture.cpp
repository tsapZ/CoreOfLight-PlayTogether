#include "video/capture.h"

#include <d3d11_4.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <windows.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

#include "video/frame_share_reader.h"

using Microsoft::WRL::ComPtr;
namespace wgc = winrt::Windows::Graphics::Capture;
namespace wgd = winrt::Windows::Graphics::DirectX;
namespace wgd3d = winrt::Windows::Graphics::DirectX::Direct3D11;

namespace coop::video {

namespace {

struct FindData {
  std::wstring part;
  HWND found = nullptr;
};

// "exe:<file name>" matches the window of a process with that exe (case-insensitive), anything else
// a part of the window's title.
BOOL CALLBACK EnumProc(HWND hwnd, LPARAM lp) {
  auto* data = reinterpret_cast<FindData*>(lp);
  if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
  if (data->part.rfind(L"exe:", 0) == 0) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return TRUE;
    wchar_t path[MAX_PATH];
    DWORD size = MAX_PATH;
    const bool ok = QueryFullProcessImageNameW(process, 0, path, &size) != 0;
    CloseHandle(process);
    if (!ok) return TRUE;
    std::wstring exe(path, size);
    exe = exe.substr(exe.find_last_of(L"\\/") + 1);
    if (_wcsicmp(exe.c_str(), data->part.c_str() + 4) == 0) {
      data->found = hwnd;
      return FALSE;
    }
    return TRUE;
  }
  wchar_t title[512];
  if (GetWindowTextW(hwnd, title, 512) <= 0) return TRUE;
  if (std::wstring(title).find(data->part) != std::wstring::npos) {
    data->found = hwnd;
    return FALSE;
  }
  return TRUE;
}

int64_t NowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

}  // namespace

bool WindowAlive(void* hwnd) { return hwnd && IsWindow(static_cast<HWND>(hwnd)); }

void* FindWindowByTitle(const std::string& part) {
  FindData data;
  const int n = MultiByteToWideChar(CP_UTF8, 0, part.c_str(), -1, nullptr, 0);
  data.part.resize(n > 0 ? n - 1 : 0);
  if (n > 1) MultiByteToWideChar(CP_UTF8, 0, part.c_str(), -1, data.part.data(), n);
  EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&data));
  return data.found;
}

struct WindowCapture::Impl {
  wgd3d::IDirect3DDevice device{nullptr};
  wgc::GraphicsCaptureItem item{nullptr};
  wgc::Direct3D11CaptureFramePool pool{nullptr};
  wgc::GraphicsCaptureSession session{nullptr};
  wgc::Direct3D11CaptureFramePool::FrameArrived_revoker revoker;
  ComPtr<ID3D11Device> d3d;
  ComPtr<ID3D11DeviceContext> context;
  HWND hwnd = nullptr;
  int client_x = 0, client_y = 0, client_w = 0, client_h = 0;

  std::mutex mutex;
  ComPtr<ID3D11Texture2D> newest;  // our copy of the newest frame
  int width = 0, height = 0;
  int64_t arrived_us = 0;
  bool fresh = false;
  std::condition_variable fresh_cv;  // WaitFresh
  uint64_t arrived_count = 0, replaced_count = 0;  // Counts (under mutex)
  int64_t min_update_us = -1;          // SetMinUpdateInterval
  int64_t min_update_default_us = -1;  // the session's own value, read at Start
  int64_t callback_max_us = 0;

  bool windows_only = false;           // SetWindowsOnly
  int stream_fps = 60;                 // SetStreamFps
  int64_t windows_tried_us = 0;        // Windows' capture started again (GamePicturesStopped)
  std::atomic<bool> from_game{false};  // the game's own pictures come: Windows' are not used any more
  FrameShareReader share;

  // Our copy of a frame into `newest` (under mutex).
  bool Keep(ID3D11Texture2D* surface, D3D11_TEXTURE2D_DESC desc) {
    D3D11_TEXTURE2D_DESC have{};
    if (newest) newest->GetDesc(&have);
    if (!newest || have.Width != desc.Width || have.Height != desc.Height || have.Format != desc.Format) {
      desc.Usage = D3D11_USAGE_DEFAULT;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
      desc.CPUAccessFlags = 0;
      desc.MiscFlags = 0;
      newest.Reset();
      if (FAILED(d3d->CreateTexture2D(&desc, nullptr, &newest))) return false;
    }
    context->CopyResource(newest.Get(), surface);
    return true;
  }

  void Arrived(int64_t arrived) {
    arrived_us = arrived;
    ++arrived_count;
    if (fresh) ++replaced_count;
    fresh = true;
    fresh_cv.notify_all();
    callback_max_us = std::max(callback_max_us, NowUs() - arrived);
  }

  // The game's own picture: exactly the window's inside.
  void OnGamePicture(ID3D11Texture2D* picture) {
    const int64_t arrived = NowUs();
    D3D11_TEXTURE2D_DESC desc{};
    picture->GetDesc(&desc);
    std::lock_guard lock(mutex);
    if (!Keep(picture, desc)) return;
    from_game = true;
    client_x = client_y = 0;
    client_w = width = int(desc.Width);
    client_h = height = int(desc.Height);
    Arrived(arrived);
  }

  // Windows' capture of the window; throws a winrt::hresult_error.
  void StartWindowsCapture(const std::shared_ptr<Impl>& self) {
    auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
    winrt::check_hresult(interop->CreateForWindow(hwnd,
                                                  winrt::guid_of<wgc::GraphicsCaptureItem>(),
                                                  winrt::put_abi(item)));
    pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
        device, wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, item.Size());
    // A callback that is still running when all this ends keeps what it works on.
    revoker = pool.FrameArrived(winrt::auto_revoke,
                                [weak = std::weak_ptr<Impl>(self)](const auto& sender, const auto&) {
                                  if (const auto impl = weak.lock()) impl->OnFrame(sender);
                                });
    session = pool.CreateCaptureSession(item);
    try {
      session.IsBorderRequired(false);  // Windows 11: no yellow border around the game
    } catch (...) {
    }
    try {
      session.IsCursorCaptureEnabled(false);
    } catch (...) {
    }
    // MinUpdateInterval: Windows 11 24H2 and later (an older Windows throws: the interface isn't there).
    try {
      min_update_default_us =
          std::chrono::duration_cast<std::chrono::microseconds>(session.MinUpdateInterval()).count();
      if (min_update_us >= 0) session.MinUpdateInterval(std::chrono::microseconds(min_update_us));
    } catch (...) {
      min_update_default_us = -1;
    }
    session.StartCapture();
  }

  // The game's pictures came and have stopped for two seconds (its textures failed at a new size, say): Windows'
  // capture again until they are back. Also true while the game is loading or minimized, which does no harm.
  bool GamePicturesStopped() {
    std::lock_guard lock(mutex);
    const int64_t now = NowUs();
    if (!from_game || session || now - arrived_us < 2'000'000 || now - windows_tried_us < 2'000'000) return false;
    windows_tried_us = now;
    from_game = false;
    return true;
  }

  void StopWindowsCapture() {
    try {
      revoker.revoke();
      if (session) session.Close();
      if (pool) pool.Close();
    } catch (...) {
    }
    session = nullptr;
    pool = nullptr;
    item = nullptr;
  }

  void OnFrame(const wgc::Direct3D11CaptureFramePool& sender) {
    const wgc::Direct3D11CaptureFrame frame = sender.TryGetNextFrame();
    if (!frame || from_game) return;
    const int64_t arrived = NowUs();
    const auto size = frame.ContentSize();
    auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
    ComPtr<ID3D11Texture2D> surface;
    if (FAILED(access->GetInterface(IID_PPV_ARGS(&surface)))) return;
    D3D11_TEXTURE2D_DESC desc{};
    surface->GetDesc(&desc);
    // Our own texture: the pool's surface goes back to it at the end of this callback.
    std::lock_guard lock(mutex);
    if (from_game || !Keep(surface.Get(), desc)) return;
    width = std::min<int>(size.Width, int(desc.Width));
    height = std::min<int>(size.Height, int(desc.Height));
    // The client area inside the captured frame (the frame is the window's visible bounds).
    RECT frame_rect{}, client{};
    POINT origin{0, 0};
    client_x = client_y = 0;
    client_w = width;
    client_h = height;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame_rect, sizeof frame_rect)) &&
        GetClientRect(hwnd, &client) && ClientToScreen(hwnd, &origin)) {
      const int x = origin.x - frame_rect.left, y = origin.y - frame_rect.top;
      const int w = client.right - client.left, h = client.bottom - client.top;
      if (x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= width && y + h <= height) {
        client_x = x;
        client_y = y;
        client_w = w;
        client_h = h;
      }
    }
    Arrived(arrived);
    // A window that changed size: the pool follows it.
    if (size.Width != int(desc.Width) || size.Height != int(desc.Height)) {
      pool.Recreate(device, wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
    }
  }
};

void TextureSize(ID3D11Texture2D* texture, unsigned* width, unsigned* height) {
  D3D11_TEXTURE2D_DESC whole{};
  texture->GetDesc(&whole);
  *width = whole.Width;
  *height = whole.Height;
}

void ReleaseTexture(ID3D11Texture2D* texture) { texture->Release(); }

void UseRealPixels() { SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); }

WindowCapture::WindowCapture() : impl_(std::make_shared<Impl>()) {}

void WindowCapture::SetMinUpdateInterval(int64_t us) { impl_->min_update_us = us; }
void WindowCapture::SetWindowsOnly(bool on) { impl_->windows_only = on; }
void WindowCapture::SetStreamFps(int fps) { impl_->stream_fps = std::max(1, fps); }
bool WindowCapture::FromGame() const { return impl_->from_game; }
void WindowCapture::StopGamePictures() { impl_->share.Stop(); }
std::string WindowCapture::GameProblem() const { return impl_->share.problem(); }

bool WindowCapture::WaitFresh(int64_t until_us) {
  std::unique_lock lock(impl_->mutex);
  const int64_t now = NowUs();
  if (impl_->fresh || until_us <= now) return impl_->fresh;
  return impl_->fresh_cv.wait_for(lock, std::chrono::microseconds(until_us - now), [&] { return impl_->fresh; });
}
int64_t WindowCapture::DefaultMinUpdateIntervalUs() const { return impl_->min_update_default_us; }

void WindowCapture::Counts(uint64_t* arrived, uint64_t* replaced, int64_t* callback_max_us) {
  std::lock_guard lock(impl_->mutex);
  *arrived = impl_->arrived_count;
  *replaced = impl_->replaced_count;
  *callback_max_us = impl_->callback_max_us;
}
WindowCapture::~WindowCapture() { Stop(); }

bool WindowCapture::Start(void* hwnd, ID3D11Device* device, std::string* error) {
  try {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
  } catch (...) {
    // already initialised on this thread: fine
  }
  try {
    if (!wgc::GraphicsCaptureSession::IsSupported()) {
      if (error) *error = "Windows.Graphics.Capture is not supported here";
      return false;
    }
    impl_->d3d = device;
    impl_->hwnd = static_cast<HWND>(hwnd);
    device->GetImmediateContext(&impl_->context);
    ComPtr<IDXGIDevice> dxgi;
    if (FAILED(impl_->d3d.As(&dxgi))) {
      if (error) *error = "the capture's DXGI device";
      return false;
    }
    winrt::com_ptr<::IInspectable> inspectable;
    winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), inspectable.put()));
    impl_->device = inspectable.as<wgd3d::IDirect3DDevice>();
    impl_->StartWindowsCapture(impl_);
    if (!impl_->windows_only) {
      DWORD process_id = 0;
      GetWindowThreadProcessId(impl_->hwnd, &process_id);
      // Two thirds of the stream's frame time: a game at the stream's own rate never loses a picture that comes a little
      // early, and one at twice the rate gives every second one.
      impl_->share.Start(process_id, device, uint32_t(1'000'000 * 2 / 3 / impl_->stream_fps),
                         [impl = impl_.get()](ID3D11Texture2D* picture) { impl->OnGamePicture(picture); });
    }
    return true;
  } catch (const winrt::hresult_error& e) {
    if (error) {
      char buf[96];
      std::snprintf(buf, sizeof buf, "window capture failed (0x%08X)", static_cast<unsigned>(e.code().value));
      *error = buf;
    }
    return false;
  }
}
ID3D11Texture2D* WindowCapture::TakeNewest(int* x, int* y, int* width, int* height, int64_t* arrived_us) {
  // Not under the mutex: it waits for a callback that may want it.
  if (impl_->from_game && impl_->session) impl_->StopWindowsCapture();
  if (impl_->GamePicturesStopped()) {
    try {
      impl_->StartWindowsCapture(impl_);
    } catch (const winrt::hresult_error&) {
      impl_->StopWindowsCapture();
      impl_->from_game = true;  // tried again in two seconds
    }
  }
  std::lock_guard lock(impl_->mutex);
  if (!impl_->fresh || !impl_->newest) return nullptr;
  impl_->fresh = false;
  *x = impl_->client_x;
  *y = impl_->client_y;
  *width = impl_->client_w;
  *height = impl_->client_h;
  *arrived_us = impl_->arrived_us;
  ID3D11Texture2D* texture = impl_->newest.Get();
  texture->AddRef();
  return texture;
}

void WindowCapture::Stop() {
  impl_->share.Stop();
  impl_->StopWindowsCapture();
}

}  // namespace coop::video
