#include "video/viewer.h"

#include <d3d11_4.h>
#include <dxgi1_5.h>
#include <windows.h>
#include <mfapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <future>
#include <mutex>
#include <optional>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace coop::video {

namespace {

// Exclusive use of the device against a decoder on it (Media Foundation's contract for a shared device: the decoder
// locks it around its DXVA calls, every other user around theirs). Without a manager only D3D's per-call protection.
class DeviceLock {
 public:
  DeviceLock(IMFDXGIDeviceManager* manager, HANDLE handle) {
    if (!manager || !handle) {
      ok_ = true;
      return;
    }
    ComPtr<ID3D11Device> device;
    if (SUCCEEDED(manager->LockDevice(handle, IID_PPV_ARGS(&device), TRUE))) {
      manager_ = manager;
      handle_ = handle;
      ok_ = true;
    }
  }
  ~DeviceLock() {
    if (manager_) manager_->UnlockDevice(handle_, FALSE);
  }
  DeviceLock(const DeviceLock&) = delete;
  DeviceLock& operator=(const DeviceLock&) = delete;
  bool ok() const { return ok_; }

 private:
  IMFDXGIDeviceManager* manager_ = nullptr;
  HANDLE handle_ = nullptr;
  bool ok_ = false;
};

}  // namespace

struct Viewer::Impl {
  std::thread thread;
  std::atomic<bool> stop{false};
  std::atomic<bool> closed{false};
  PresentedCallback on_presented;

  // The newest frame from the decoder.
  std::mutex mutex;
  std::condition_variable cv;
  std::vector<uint8_t> pending;
  int pending_bw = 0, pending_bh = 0, pending_w = 0, pending_h = 0;
  uint32_t pending_frame = 0;
  bool has_pending = false;
  // ShowTexture: the newest picture copied on the card (pending_bw x pending_bh, the decoder's surface size);
  // pending_on_card says it is this one and not `pending`. Copies into and out of it happen under the mutex, so the
  // card does them in that order.
  ComPtr<ID3D11Texture2D> pending_texture;
  bool pending_on_card = false;

  // Created on the viewer thread; the device is multithread-protected (a decoder works on it, ShowTexture copies
  // from the decode thread), the rest is the viewer thread's.
  HWND hwnd = nullptr;
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  // The device's manager for a decoder on it; a handle for the viewer thread and one for ShowTexture's thread.
  ComPtr<IMFDXGIDeviceManager> manager;
  HANDLE run_handle = nullptr, show_handle = nullptr;

  ~Impl() {
    if (manager) {
      if (run_handle) manager->CloseDeviceHandle(run_handle);
      if (show_handle) manager->CloseDeviceHandle(show_handle);
    }
  }
  ComPtr<ID3D11VideoDevice> video_device;
  ComPtr<ID3D11VideoContext> video_context;
  ComPtr<IDXGISwapChain1> swap_chain;
  bool tearing = false;
  ComPtr<ID3D11Texture2D> staging, texture;
  ComPtr<ID3D11VideoProcessorEnumerator> enumerator;
  ComPtr<ID3D11VideoProcessor> processor;
  ComPtr<ID3D11VideoProcessorInputView> input_view;
  int tex_w = 0, tex_h = 0;
  int client_w = 0, client_h = 0;
  bool resized = false;
  // F11 / Alt+Enter: borderless over the whole monitor and back;
  // Esc leaves it too.
  bool fullscreen = false;
  LONG_PTR windowed_style = 0;
  RECT windowed_rect{};
  // The stats line (F3): drawn with GDI into a small opaque BGRA box, which goes over the back buffer's corner after
  // the picture. A picture that stands still is drawn again for it, so a stall shows as 0 FPS.
  std::function<std::string()> stats;
  bool show_stats = false, redraw = false;
  std::chrono::steady_clock::time_point stats_next{};
  std::vector<uint32_t> stats_box;
  int stats_w = 0, stats_h = 0, stats_for_height = 0;
  int last_w = 0, last_h = 0;  // the picture in `texture` (0: none yet)

  void RenderStats(int back_height) {
    stats_next = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    stats_for_height = back_height;
    stats_box.clear();
    const std::string text = stats();
    const int px = std::clamp(back_height / 45, 14, 48), pad = px / 2;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return;
    HFONT font = CreateFontW(-px, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ old_font = font ? SelectObject(dc, font) : nullptr;
    RECT area{};
    DrawTextA(dc, text.c_str(), -1, &area, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    const int w = int(area.right) + 2 * pad, h = int(area.bottom) + pad;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;  // top row first
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap && bits) {
      HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
      RECT all{0, 0, w, h};
      SetBkColor(dc, RGB(12, 20, 38));
      ExtTextOutA(dc, 0, 0, ETO_OPAQUE, &all, "", 0, nullptr);
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, RGB(255, 255, 255));
      RECT inside{pad, pad / 2, w - pad, h - pad / 2};
      DrawTextA(dc, text.c_str(), -1, &inside, DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER);
      GdiFlush();
      const auto* from = static_cast<const uint32_t*>(bits);
      stats_box.assign(from, from + size_t(w) * h);
      for (uint32_t& pixel : stats_box) pixel |= 0xFF000000u;
      stats_w = w;
      stats_h = h;
      SelectObject(dc, old_bitmap);
    }
    if (bitmap) DeleteObject(bitmap);
    if (old_font) SelectObject(dc, old_font);
    if (font) DeleteObject(font);
    DeleteDC(dc);
  }

  void ToggleFullscreen() {
    if (!fullscreen) {
      MONITORINFO info{sizeof info};
      if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info)) return;
      windowed_style = GetWindowLongPtrW(hwnd, GWL_STYLE);
      GetWindowRect(hwnd, &windowed_rect);
      SetWindowLongPtrW(hwnd, GWL_STYLE, (windowed_style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
      const RECT& m = info.rcMonitor;
      SetWindowPos(hwnd, HWND_TOP, m.left, m.top, m.right - m.left, m.bottom - m.top,
                   SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    } else {
      SetWindowLongPtrW(hwnd, GWL_STYLE, windowed_style);
      const RECT& r = windowed_rect;
      SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                   SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    }
    fullscreen = !fullscreen;
  }

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
      case WM_SIZE:
        if (self) {
          self->client_w = LOWORD(lp);
          self->client_h = HIWORD(lp);
          self->resized = true;
        }
        return 0;
      case WM_KEYDOWN:
        if (self && (wp == VK_F11 || (wp == VK_ESCAPE && self->fullscreen))) {
          self->ToggleFullscreen();
          return 0;
        }
        if (self && wp == VK_F3 && !(HIWORD(lp) & KF_REPEAT)) {
          self->show_stats = !self->show_stats;
          self->stats_box.clear();
          self->redraw = true;
          return 0;
        }
        break;
      case WM_SYSKEYDOWN:
        if (self && wp == VK_RETURN && (HIWORD(lp) & KF_ALTDOWN) && !(HIWORD(lp) & KF_REPEAT)) {
          self->ToggleFullscreen();
          return 0;
        }
        break;
      case WM_SYSCHAR:
        if (wp == VK_RETURN) return 0;  // Alt+Enter: no beep
        break;
      case WM_DPICHANGED: {  // moved to a screen with another scaling: the size Windows suggests
        const RECT& r = *reinterpret_cast<const RECT*>(lp);
        if (self && !self->fullscreen) {
          SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
      }
      case kActivateMessage:
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);  // allowed: Core of Light, in front, started this process
        return 0;
      case WM_CLOSE:
        if (self) self->closed = true;
        DestroyWindow(hwnd);
        return 0;
      case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
      default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

  static constexpr UINT kActivateMessage = WM_APP + 1;  // Activate(), from another thread

  bool CreateWindowAndDevice(const std::string& title, std::string& error) {
    // This thread's window in real pixels: without it Windows stretches a small picture on a scaled screen (laptops
    // at 125 or 150 %). Only here: the host's capture keeps the process's own setting.
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW (the A form without UNICODE)
    wc.lpszClassName = L"SkylandersCoopViewer";
    RegisterClassW(&wc);
    std::wstring wtitle(title.begin(), title.end());
    // In the middle of the main screen, 16:9, as large as fits in nine tenths of it (without the taskbar).
    RECT work{0, 0, 1280, 720};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    RECT frame{};
    AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForSystem());
    const int frame_w = int(frame.right - frame.left), frame_h = int(frame.bottom - frame.top);
    const int work_w = int(work.right - work.left), work_h = int(work.bottom - work.top);
    int picture_w = std::max(320, work_w * 9 / 10 - frame_w);
    int picture_h = picture_w * 9 / 16;
    if (picture_h > work_h * 9 / 10 - frame_h) {
      picture_h = std::max(180, work_h * 9 / 10 - frame_h);
      picture_w = picture_h * 16 / 9;
    }
    const int outer_w = picture_w + frame_w, outer_h = picture_h + frame_h;
    hwnd = CreateWindowExW(0, wc.lpszClassName, wtitle.c_str(), WS_OVERLAPPEDWINDOW, int(work.left) + (work_w - outer_w) / 2,
                           int(work.top) + (work_h - outer_h) / 2, outer_w, outer_h, nullptr, nullptr, wc.hInstance,
                           nullptr);
    if (!hwnd) {
      error = "the viewer window";
      return false;
    }
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);  // not in front of whatever the user is doing (Activate() later)
    RECT client{};
    GetClientRect(hwnd, &client);
    client_w = client.right;
    client_h = client.bottom;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                 D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, levels, 2,
                                 D3D11_SDK_VERSION, &device, nullptr, &context))) {
      error = "D3D11CreateDevice for the viewer";
      return false;
    }
    if (FAILED(device.As(&video_device)) || FAILED(context.As(&video_context))) {
      error = "the D3D11 video processor";
      return false;
    }
    ComPtr<ID3D11Multithread> multithread;
    if (SUCCEEDED(device.As(&multithread))) multithread->SetMultithreadProtected(TRUE);
    UINT token = 0;
    if (FAILED(MFCreateDXGIDeviceManager(&token, &manager)) || FAILED(manager->ResetDevice(device.Get(), token)) ||
        FAILED(manager->OpenDeviceHandle(&run_handle)) || FAILED(manager->OpenDeviceHandle(&show_handle))) {
      manager.Reset();  // no decoder on this device then (the guest decodes in software)
    }
    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    device.As(&dxgi_device);
    dxgi_device->GetAdapter(&adapter);
    adapter->GetParent(IID_PPV_ARGS(&factory));
    ComPtr<IDXGIFactory5> factory5;
    BOOL allow = FALSE;
    if (SUCCEEDED(factory.As(&factory5)) &&
        SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof allow))) {
      tearing = allow == TRUE;
    }
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Flags = tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    if (FAILED(factory->CreateSwapChainForHwnd(device.Get(), hwnd, &desc, nullptr, nullptr, &swap_chain))) {
      error = "the viewer's swap chain";
      return false;
    }
    // Alt+Enter is ours (borderless): DXGI's own would switch to exclusive fullscreen, where the tearing Present
    // flag is invalid and the picture would stop (review 2026-12-08).
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    return true;
  }

  // The NV12 textures and the video processor for a picture of this size.
  bool Prepare(int bw, int bh) {
    if (bw == tex_w && bh == tex_h && processor) return true;
    input_view.Reset();
    processor.Reset();
    enumerator.Reset();
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = UINT(bw);
    desc.Height = UINT(bh);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_NV12;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return false;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.CPUAccessFlags = 0;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) {
      desc.BindFlags = 0;
      if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) return false;
    }
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputWidth = UINT(bw);
    content.InputHeight = UINT(bh);
    content.OutputWidth = 3840;  // the largest window it may scale to; the rects below say the real size
    content.OutputHeight = 2160;
    content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    if (FAILED(video_device->CreateVideoProcessorEnumerator(&content, &enumerator))) return false;
    if (FAILED(video_device->CreateVideoProcessor(enumerator.Get(), 0, &processor))) return false;
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC in_desc{};
    in_desc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    if (FAILED(video_device->CreateVideoProcessorInputView(texture.Get(), enumerator.Get(), &in_desc, &input_view))) {
      return false;
    }
    video_context->VideoProcessorSetStreamAutoProcessingMode(processor.Get(), 0, FALSE);
    tex_w = bw;
    tex_h = bh;
    return true;
  }

  void Upload(const std::vector<uint8_t>& nv12, int bw, int bh) {
    DeviceLock lock(manager.Get(), run_handle);
    if (!lock.ok()) return;
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_WRITE, 0, &map))) return;
    auto* dst = static_cast<uint8_t*>(map.pData);
    for (int row = 0; row < bh; ++row) std::memcpy(dst + size_t(row) * map.RowPitch, nv12.data() + size_t(row) * bw, bw);
    uint8_t* uv = dst + size_t(map.RowPitch) * bh;  // NV12 in a mapped texture: chroma after RowPitch * Height
    const uint8_t* src_uv = nv12.data() + size_t(bw) * bh;
    for (int row = 0; row < bh / 2; ++row) std::memcpy(uv + size_t(row) * map.RowPitch, src_uv + size_t(row) * bw, bw);
    context->Unmap(staging.Get(), 0);
    context->CopyResource(texture.Get(), staging.Get());
  }

  void Draw(int w, int h) {
    std::optional<DeviceLock> lock;
    lock.emplace(manager.Get(), run_handle);
    if (!lock->ok()) return;
    if (resized && client_w > 0 && client_h > 0) {
      swap_chain->ResizeBuffers(0, UINT(client_w), UINT(client_h), DXGI_FORMAT_UNKNOWN,
                                tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
      resized = false;
    }
    ComPtr<ID3D11Texture2D> back;
    if (FAILED(swap_chain->GetBuffer(0, IID_PPV_ARGS(&back)))) return;
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC out_desc{};
    out_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11VideoProcessorOutputView> output_view;
    if (FAILED(video_device->CreateVideoProcessorOutputView(back.Get(), enumerator.Get(), &out_desc, &output_view))) {
      return;
    }
    // The picture as large as fits, aspect ratio kept, black around it.
    D3D11_TEXTURE2D_DESC back_desc{};
    back->GetDesc(&back_desc);
    const int bw = int(back_desc.Width), bh = int(back_desc.Height);
    int dw = bw, dh = bw * h / w;
    if (dh > bh) {
      dh = bh;
      dw = bh * w / h;
    }
    const RECT src{0, 0, w, h};
    const RECT dst{(bw - dw) / 2, (bh - dh) / 2, (bw - dw) / 2 + dw, (bh - dh) / 2 + dh};
    const RECT target{0, 0, bw, bh};
    video_context->VideoProcessorSetStreamSourceRect(processor.Get(), 0, TRUE, &src);
    video_context->VideoProcessorSetStreamDestRect(processor.Get(), 0, TRUE, &dst);
    video_context->VideoProcessorSetOutputTargetRect(processor.Get(), TRUE, &target);
    D3D11_VIDEO_COLOR black{};
    black.RGBA = {0.0f, 0.0f, 0.0f, 1.0f};
    video_context->VideoProcessorSetOutputBackgroundColor(processor.Get(), FALSE, &black);
    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.pInputSurface = input_view.Get();
    video_context->VideoProcessorBlt(processor.Get(), output_view.Get(), 0, 1, &stream);
    if (show_stats && stats) {
      if (stats_box.empty() || stats_for_height != bh || std::chrono::steady_clock::now() >= stats_next) RenderStats(bh);
      const int margin = std::max(4, bh / 90);
      const int right = std::min(bw, margin + stats_w), bottom = std::min(bh, margin + stats_h);
      if (!stats_box.empty() && right > margin && bottom > margin) {
        const D3D11_BOX box{UINT(margin), UINT(margin), 0, UINT(right), UINT(bottom), 1};
        context->UpdateSubresource(back.Get(), 0, &box, stats_box.data(), UINT(stats_w) * 4, 0);
      }
    }
    lock.reset();  // Present outside the lock: the decoder never waits for it
    swap_chain->Present(0, tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
  }

  void Run(const std::string& title, std::promise<std::string>* started) {
    std::string error;
    if (!CreateWindowAndDevice(title, error)) {
      started->set_value(error.empty() ? "viewer" : error);
      closed = true;
      return;
    }
    started->set_value("");
    std::vector<uint8_t> frame;
    while (!stop) {
      bool on_card = false;
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) closed = true;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
      if (closed) break;
      int bw = 0, bh = 0, w = 0, h = 0;
      uint32_t number = 0;
      bool again = false;  // no new picture, but the stats line changed: the last one once more
      {
        std::unique_lock lock(mutex);
        // Wake for a frame, or every 10 ms for the window's messages.
        cv.wait_for(lock, std::chrono::milliseconds(10), [&] { return has_pending || stop.load(); });
        if (!has_pending) {
          const bool stale = show_stats && std::chrono::steady_clock::now() >= stats_next + std::chrono::milliseconds(100);
          if (last_w <= 0 || !(redraw || stale)) continue;
          again = true;
        }
        on_card = !again && pending_on_card;
        if (again) {
          w = last_w;
          h = last_h;
        } else if (on_card) {
          last_w = 0;
          // On the card: into the processor's texture now, under the lock (ShowTexture's next copy comes after it).
          if (pending_texture && Prepare(pending_bw, pending_bh)) {
            DeviceLock device_lock(manager.Get(), run_handle);
            if (device_lock.ok()) context->CopyResource(texture.Get(), pending_texture.Get());
          } else {
            has_pending = false;
            continue;
          }
        } else {
          frame.swap(pending);
        }
        if (!again) {
          bw = pending_bw;
          bh = pending_bh;
          w = pending_w;
          h = pending_h;
          number = pending_frame;
          has_pending = false;
        }
      }
      redraw = false;
      if (again) {
        Draw(w, h);
        continue;
      }
      if (!on_card) {
        last_w = 0;
        if (!Prepare(bw, bh)) continue;
        Upload(frame, bw, bh);
      }
      last_w = w;
      last_h = h;
      Draw(w, h);
      if (on_presented) on_presented(number);
    }
    if (hwnd && !closed) DestroyWindow(hwnd);
  }
};

Viewer::Viewer() : impl_(std::make_unique<Impl>()) {}

Viewer::~Viewer() { Stop(); }

void Viewer::Activate() {
  if (impl_->hwnd) PostMessageW(impl_->hwnd, Impl::kActivateMessage, 0, 0);
}

bool Viewer::Start(const std::string& title, PresentedCallback on_presented, std::string* error) {
  impl_->on_presented = std::move(on_presented);
  std::promise<std::string> started;
  auto result = started.get_future();
  impl_->thread = std::thread([this, title, &started] { impl_->Run(title, &started); });
  const std::string message = result.get();
  if (!message.empty()) {
    if (error) *error = message;
    Stop();
    return false;
  }
  return true;
}

void Viewer::SetStats(std::function<std::string()> text, bool visible) {
  impl_->stats = std::move(text);
  impl_->show_stats = visible;
}

void Viewer::Show(const std::vector<uint8_t>& nv12, int buffer_width, int buffer_height, int width, int height,
                  uint32_t frame) {
  if (nv12.size() < size_t(buffer_width) * buffer_height * 3 / 2) return;
  {
    std::lock_guard lock(impl_->mutex);
    impl_->pending.assign(nv12.begin(), nv12.end());
    impl_->pending_on_card = false;
    impl_->pending_bw = buffer_width;
    impl_->pending_bh = buffer_height;
    impl_->pending_w = width;
    impl_->pending_h = height;
    impl_->pending_frame = frame;
    impl_->has_pending = true;
  }
  impl_->cv.notify_one();
}

IMFDXGIDeviceManager* Viewer::device_manager() const { return impl_->manager.Get(); }

void Viewer::ShowTexture(ID3D11Texture2D* source, unsigned subresource, int width, int height, uint32_t frame) {
  if (!source || !impl_->device) return;
  D3D11_TEXTURE2D_DESC desc{};
  source->GetDesc(&desc);
  if (desc.Format != DXGI_FORMAT_NV12) return;
  {
    std::lock_guard lock(impl_->mutex);
    auto& im = *impl_;
    D3D11_TEXTURE2D_DESC have{};
    if (im.pending_texture) im.pending_texture->GetDesc(&have);
    if (!im.pending_texture || have.Width != desc.Width || have.Height != desc.Height) {
      im.has_pending = false;  // a frame still waiting was in the old texture (the review: a null copy source)
      im.pending_on_card = false;
      D3D11_TEXTURE2D_DESC make{};
      make.Width = desc.Width;
      make.Height = desc.Height;
      make.MipLevels = 1;
      make.ArraySize = 1;
      make.Format = DXGI_FORMAT_NV12;
      make.SampleDesc.Count = 1;
      make.Usage = D3D11_USAGE_DEFAULT;
      im.pending_texture.Reset();
      if (FAILED(im.device->CreateTexture2D(&make, nullptr, &im.pending_texture))) return;
    }
    DeviceLock device_lock(im.manager.Get(), im.show_handle);
    if (!device_lock.ok()) return;
    im.context->CopySubresourceRegion(im.pending_texture.Get(), 0, 0, 0, 0, source, subresource, nullptr);
    im.pending_on_card = true;
    im.pending_bw = int(desc.Width);
    im.pending_bh = int(desc.Height);
    im.pending_w = width;
    im.pending_h = height;
    im.pending_frame = frame;
    im.has_pending = true;
  }
  impl_->cv.notify_one();
}

bool Viewer::closed() const { return impl_->closed; }
void Viewer::SetNotice(std::string) {}
void Viewer::SayHold(float) {}

void Viewer::Hide() {
  if (impl_->hwnd) ShowWindowAsync(impl_->hwnd, SW_HIDE);  // another thread's window: not waited for
}

bool Viewer::focused() const {
  const HWND front = GetForegroundWindow();
  return front != nullptr && front == impl_->hwnd;
}

bool Viewer::KeyHeld(int vk) const { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

void Viewer::Stop() {
  impl_->stop = true;
  impl_->cv.notify_one();
  if (impl_->thread.joinable()) impl_->thread.join();
}

}  // namespace coop::video
