#include "video/h264.h"

#include "video/mf_util.h"

#include <d3d11_4.h>

#include <iterator>

namespace coop::video {

using namespace mf;

bool StartMediaFoundation(std::string* error) {
  CHECK_HR(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "CoInitializeEx");
  CHECK_HR(MFStartup(MF_VERSION, MFSTARTUP_LITE), "MFStartup (no Media Foundation: a Windows N edition?)");
  return true;
}

void StopMediaFoundation() {
  MFShutdown();
  CoUninitialize();
}

// --- Decoder ----------------------------------------------------------------------------------

bool HevcDecoderAvailable() {
  MFT_REGISTER_TYPE_INFO in_info{MFMediaType_Video, MFVideoFormat_HEVC};
  MFT_REGISTER_TYPE_INFO out_info{MFMediaType_Video, MFVideoFormat_NV12};
  IMFActivate** list = nullptr;
  UINT32 count = 0;
  if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, &in_info,
                       &out_info, &list, &count))) {
    return false;
  }
  for (UINT32 i = 0; i < count; ++i) list[i]->Release();
  CoTaskMemFree(list);
  return count > 0;
}

struct H264Decoder::Impl {
  ComPtr<IMFTransform> mft;
  bool hevc = false;
  // hardware: the decoder's own D3D11 device (not the viewer's) and the manager that hands it to the decoder.
  ComPtr<ID3D11Device> device;
  ComPtr<IMFDXGIDeviceManager> manager;
  bool hardware = false;
  bool on_card = false;  // the manager was given (the viewer's): the picture stays on its device
  ComPtr<IMFSample> last_sample;  // on_card: the last frame's sample (its surface stays out of the pool)
  ComPtr<ID3D11Texture2D> last_texture;
  UINT last_subresource = 0;
  std::vector<uint8_t> with_delimiter;  // hevc: the access unit and a delimiter after it
  int width = 0, height = 0;
  int picture_width = 0, picture_height = 0;  // the part to show
  DWORD output_size = 0;
  bool provides_samples = false;

  bool SetNv12Output(std::string* error) {
    for (DWORD i = 0;; ++i) {
      ComPtr<IMFMediaType> type;
      const HRESULT hr = mft->GetOutputAvailableType(0, i, &type);
      if (hr == MF_E_NO_MORE_TYPES) break;
      CHECK_HR(hr, "decoder output types");
      GUID subtype{};
      if (SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) && subtype == MFVideoFormat_NV12) {
        CHECK_HR(mft->SetOutputType(0, type.Get(), 0), "decoder output type");
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h))) {
          width = int(w);
          height = int(h);
          picture_width = width;
          picture_height = height == 1088 ? 1080 : height;  // without an aperture: 1080 rows come in whole blocks of 16
          for (const GUID& key : {MF_MT_MINIMUM_DISPLAY_APERTURE, MF_MT_GEOMETRIC_APERTURE}) {
            MFVideoArea area{};
            UINT32 size = 0;
            if (SUCCEEDED(type->GetBlob(key, reinterpret_cast<UINT8*>(&area), sizeof area, &size)) &&
                size == sizeof area && area.Area.cx > 0 && area.Area.cy > 0 && area.Area.cx <= LONG(w) &&
                area.Area.cy <= LONG(h)) {
              picture_width = int(area.Area.cx);
              picture_height = int(area.Area.cy);
              break;
            }
          }
        }
        MFT_OUTPUT_STREAM_INFO info{};
        CHECK_HR(mft->GetOutputStreamInfo(0, &info), "decoder stream info");
        output_size = info.cbSize ? info.cbSize : DWORD(width * height * 3 / 2);
        provides_samples = (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;
        return true;
      }
    }
    if (error) *error = "the decoder offers no NV12 output";
    return false;
  }
};

H264Decoder::H264Decoder() = default;
H264Decoder::~H264Decoder() = default;

int H264Decoder::buffer_width() const { return impl_ ? impl_->width : 0; }
bool H264Decoder::hardware() const { return impl_ && impl_->hardware; }

bool H264Decoder::ReadTexture(std::vector<uint8_t>& nv12, int* width, int* height) {
  if (!impl_ || !impl_->on_card || !impl_->last_texture || !impl_->device || !impl_->manager) return false;
  // The device is shared: locked through the manager like every other user (the decoder locks it too).
  HANDLE handle = nullptr;
  if (FAILED(impl_->manager->OpenDeviceHandle(&handle))) return false;
  ComPtr<ID3D11Device> locked;
  if (FAILED(impl_->manager->LockDevice(handle, IID_PPV_ARGS(&locked), TRUE))) {
    impl_->manager->CloseDeviceHandle(handle);
    return false;
  }
  struct Unlock {
    IMFDXGIDeviceManager* manager;
    HANDLE handle;
    ~Unlock() {
      manager->UnlockDevice(handle, FALSE);
      manager->CloseDeviceHandle(handle);
    }
  } unlock{impl_->manager.Get(), handle};
  D3D11_TEXTURE2D_DESC desc{};
  impl_->last_texture->GetDesc(&desc);
  desc.MipLevels = 1;
  desc.ArraySize = 1;
  desc.Usage = D3D11_USAGE_STAGING;
  desc.BindFlags = 0;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  desc.MiscFlags = 0;
  ComPtr<ID3D11Texture2D> staging;
  if (FAILED(impl_->device->CreateTexture2D(&desc, nullptr, &staging))) return false;
  ComPtr<ID3D11DeviceContext> context;
  impl_->device->GetImmediateContext(&context);
  context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, impl_->last_texture.Get(), impl_->last_subresource,
                                 nullptr);
  D3D11_MAPPED_SUBRESOURCE map{};
  if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
  const int w = int(desc.Width), h = int(desc.Height);
  nv12.resize(size_t(w) * h * 3 / 2);
  const auto* src = static_cast<const uint8_t*>(map.pData);
  for (int row = 0; row < h * 3 / 2; ++row) {  // luma rows, then the chroma rows after RowPitch * Height
    std::memcpy(nv12.data() + size_t(row) * w, src + size_t(row) * map.RowPitch, size_t(w));
  }
  context->Unmap(staging.Get(), 0);
  if (width) *width = w;
  if (height) *height = h;
  return true;
}

ID3D11Texture2D* H264Decoder::texture(unsigned* subresource) const {
  if (!impl_ || !impl_->on_card || !impl_->last_texture) return nullptr;
  if (subresource) *subresource = impl_->last_subresource;
  return impl_->last_texture.Get();
}

namespace {

// The decoder on the card: the given device manager (and its device), else a new D3D11 device with video support
// and a manager on it; false with the reason when the decoder isn't D3D11-aware or refuses it.
bool GiveDecoderTheCard(IMFTransform* mft, IMFDXGIDeviceManager* given, ComPtr<ID3D11Device>& device,
                        ComPtr<IMFDXGIDeviceManager>& manager, std::string& why) {
  ComPtr<IMFAttributes> attributes;
  UINT32 aware = 0;
  if (FAILED(mft->GetAttributes(&attributes)) || FAILED(attributes->GetUINT32(MF_SA_D3D11_AWARE, &aware)) || !aware) {
    why = "the decoder doesn't take a D3D11 device";
    return false;
  }
  const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                      D3D_FEATURE_LEVEL_10_0};
  if (given) {
    manager = given;
    HANDLE handle = nullptr;
    if (FAILED(manager->OpenDeviceHandle(&handle))) {
      why = "the viewer's device manager";
      return false;
    }
    const HRESULT got = manager->GetVideoService(handle, IID_PPV_ARGS(&device));
    manager->CloseDeviceHandle(handle);
    if (FAILED(got)) {
      why = "the viewer's device";
      return false;
    }
  } else if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                                      levels, UINT(std::size(levels)), D3D11_SDK_VERSION, &device, nullptr, nullptr))) {
    why = "no D3D11 device with video support";
    return false;
  }
  // The decoder works on the device from its own threads, and the viewer's thread (a given device) or the readback
  // (Lock) from others.
  ComPtr<ID3D11Multithread> multithread;
  if (SUCCEEDED(device.As(&multithread))) multithread->SetMultithreadProtected(TRUE);
  UINT token = 0;
  if (!given &&
      (FAILED(MFCreateDXGIDeviceManager(&token, &manager)) || FAILED(manager->ResetDevice(device.Get(), token)))) {
    why = "MFCreateDXGIDeviceManager";
    return false;
  }
  if (FAILED(mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, ULONG_PTR(manager.Get())))) {
    why = "the decoder refused the D3D11 device";
    return false;
  }
  return true;
}

}  // namespace

bool H264Decoder::Open(int width, int height, std::string* error, bool hevc, int worker_threads, bool hardware,
                       IMFDXGIDeviceManager* manager) {
  hardware_refused_.clear();
  if (hardware) {
    std::string why;
    if (OpenOne(width, height, &why, hevc, worker_threads, true, manager)) return true;
    hardware_refused_ = why.empty() ? std::string("unknown") : why;
    impl_.reset();
  }
  return OpenOne(width, height, error, hevc, worker_threads, false, nullptr);
}
int H264Decoder::buffer_height() const { return impl_ ? impl_->height : 0; }
int H264Decoder::picture_width() const { return impl_ ? impl_->picture_width : 0; }
int H264Decoder::picture_height() const { return impl_ ? impl_->picture_height : 0; }

bool H264Decoder::OpenOne(int width, int height, std::string* error, bool hevc, int worker_threads, bool hardware,
                          IMFDXGIDeviceManager* manager) {
  name_.clear();
  impl_ = std::make_unique<Impl>();
  impl_->width = impl_->picture_width = width;
  impl_->height = impl_->picture_height = height;
  impl_->hevc = hevc;
  auto& mft = impl_->mft;
  if (hevc) {
    MFT_REGISTER_TYPE_INFO in_info{MFMediaType_Video, MFVideoFormat_HEVC};
    MFT_REGISTER_TYPE_INFO out_info{MFMediaType_Video, MFVideoFormat_NV12};
    IMFActivate** list = nullptr;
    UINT32 count = 0;
    CHECK_HR(MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, &in_info,
                       &out_info, &list, &count),
             "MFTEnumEx");
    ComPtr<IMFActivate> activate;
    for (UINT32 i = 0; i < count; ++i) {
      if (i == 0) activate = list[i];
      list[i]->Release();
    }
    CoTaskMemFree(list);
    if (!activate) {
      if (error) *error = "no HEVC decoder (Microsoft's HEVC Video Extensions from the Store)";
      return false;
    }
    wchar_t* friendly = nullptr;
    UINT32 len = 0;
    if (SUCCEEDED(activate->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &friendly, &len))) {
      const int n = WideCharToMultiByte(CP_UTF8, 0, friendly, -1, nullptr, 0, nullptr, nullptr);
      if (n > 1) {
        name_.resize(size_t(n - 1));
        WideCharToMultiByte(CP_UTF8, 0, friendly, -1, name_.data(), n, nullptr, nullptr);
      }
      CoTaskMemFree(friendly);
    }
    CHECK_HR(activate->ActivateObject(IID_PPV_ARGS(&mft)), "the HEVC decoder");
  } else {
    CHECK_HR(CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mft)),
             "the Microsoft H.264 decoder");
    name_ = "Microsoft H.264 decoder";
  }
  // The card before the types: a decoder picks its DXVA path when the types are set.
  if (hardware) {
    std::string why;
    if (!GiveDecoderTheCard(mft.Get(), manager, impl_->device, impl_->manager, why)) {
      if (error) *error = why;
      return false;
    }
    impl_->hardware = true;
    impl_->on_card = manager != nullptr;
    name_ += " (hardware)";
  }
  ComPtr<ICodecAPI> api;
  // Low latency: without it the decoder held 30 frames back (500 ms at 60 FPS, measured
  // 2026-11-28), since the stream's SPS doesn't say how few frames it reorders. Both ways to say it.
  ComPtr<IMFAttributes> attributes;
  if (SUCCEEDED(mft->GetAttributes(&attributes))) attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
  if (SUCCEEDED(mft.As(&api))) SetBool(api.Get(), CODECAPI_AVLowLatencyMode, true);
  if (api && worker_threads > 0) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = worker_threads;
    api->SetValue(&CODECAPI_AVDecNumWorkerThreads, &v);
  }

  ComPtr<IMFMediaType> in_type;
  CHECK_HR(MFCreateMediaType(&in_type), "MFCreateMediaType");
  in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  in_type->SetGUID(MF_MT_SUBTYPE, hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264);
  in_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
  MFSetAttributeSize(in_type.Get(), MF_MT_FRAME_SIZE, UINT32(width), UINT32(height));
  CHECK_HR(mft->SetInputType(0, in_type.Get(), 0), "decoder input type");
  if (!impl_->SetNv12Output(error)) return false;
  mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
  mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
  return true;
}

bool H264Decoder::Decode(const uint8_t* data, size_t size, int64_t time_100ns, std::vector<uint8_t>& nv12,
                         bool& got_frame, int64_t& out_time_100ns, std::string* error) {
  got_frame = false;
  out_time_100ns = -1;
  impl_->last_texture.Reset();  // the last frame's surface back to the decoder's pool (the viewer copied it)
  impl_->last_sample.Reset();
  if (impl_->hevc) {
    // The HEVC decoder (HEVC Video Extensions) held each frame until the next one's delimiter came: one frame late
    // (decode_time, 2026-12-14: 299 of 300). A delimiter (type 35, pic_type 2) after the frame ends it at once.
    static const uint8_t kDelimiter[] = {0, 0, 0, 1, 0x46, 0x01, 0x50};
    impl_->with_delimiter.assign(data, data + size);
    impl_->with_delimiter.insert(impl_->with_delimiter.end(), std::begin(kDelimiter), std::end(kDelimiter));
    data = impl_->with_delimiter.data();
    size = impl_->with_delimiter.size();
  }
  ComPtr<IMFSample> sample;
  ComPtr<IMFMediaBuffer> buffer;
  if (!MakeSample(size, sample, buffer) || !CopyIn(buffer.Get(), data, size)) {
    if (error) *error = "decoder input buffer";
    return false;
  }
  sample->SetSampleTime(time_100ns);
  CHECK_HR(impl_->mft->ProcessInput(0, sample.Get(), 0), "decoder ProcessInput");
  for (;;) {
    MFT_OUTPUT_DATA_BUFFER output{};
    ComPtr<IMFSample> out_sample;
    ComPtr<IMFMediaBuffer> out_buffer;
    if (!impl_->provides_samples) {
      if (!MakeSample(impl_->output_size, out_sample, out_buffer)) {
        if (error) *error = "decoder output buffer";
        return false;
      }
      output.pSample = out_sample.Get();
    }
    DWORD status = 0;
    const HRESULT hr = impl_->mft->ProcessOutput(0, 1, &output, &status);
    if (output.pEvents) output.pEvents->Release();
    if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) break;
    if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {  // the first SPS: the real size and buffer layout
      if (!impl_->SetNv12Output(error)) return false;
      continue;
    }
    CHECK_HR(hr, "decoder ProcessOutput");
    bool copied = false;
    if (impl_->on_card) {
      // The frame's texture and subresource, the sample kept with it; an older one in the same call goes back.
      ComPtr<IMFMediaBuffer> out;
      ComPtr<IMFDXGIBuffer> dxgi;
      ComPtr<ID3D11Texture2D> texture;
      UINT index = 0;
      if (SUCCEEDED(output.pSample->GetBufferByIndex(0, &out)) && SUCCEEDED(out.As(&dxgi)) &&
          SUCCEEDED(dxgi->GetResource(IID_PPV_ARGS(&texture))) && SUCCEEDED(dxgi->GetSubresourceIndex(&index))) {
        impl_->last_sample = output.pSample;
        impl_->last_texture = texture;
        impl_->last_subresource = index;
        copied = true;
      } else {
        copied = CopyOut(output.pSample, nv12);  // not a card buffer after all: as in software (texture() is null)
      }
    } else {
      copied = CopyOut(output.pSample, nv12);
      if (copied && impl_->hardware) {
        // A card surface read back: its layout is the surface's size, which can be larger than the media type's.
        ComPtr<IMFMediaBuffer> out;
        ComPtr<IMFDXGIBuffer> dxgi;
        ComPtr<ID3D11Texture2D> texture;
        if (SUCCEEDED(output.pSample->GetBufferByIndex(0, &out)) && SUCCEEDED(out.As(&dxgi)) &&
            SUCCEEDED(dxgi->GetResource(IID_PPV_ARGS(&texture)))) {
          D3D11_TEXTURE2D_DESC desc{};
          texture->GetDesc(&desc);
          if (size_t(desc.Width) * desc.Height * 3 / 2 == nv12.size()) {
            impl_->width = int(desc.Width);
            impl_->height = int(desc.Height);
          }
        }
      }
    }
    LONGLONG when = -1;
    if (SUCCEEDED(output.pSample->GetSampleTime(&when))) out_time_100ns = when;
    if (impl_->provides_samples) output.pSample->Release();
    if (!copied) {
      if (error) *error = "decoder output copy";
      return false;
    }
    got_frame = true;
  }
  return true;
}

// --- Test picture -----------------------------------------------------------------------------

void FillTestPattern(int width, int height, uint32_t frame, std::vector<uint8_t>& nv12) {
  nv12.resize(size_t(width) * height * 3 / 2);
  uint8_t* y = nv12.data();
  const int bar = int(frame * 8 % uint32_t(width));
  for (int row = 0; row < height; ++row) {
    uint8_t* line = y + size_t(row) * width;
    for (int col = 0; col < width; ++col) {
      const bool in_bar = col >= bar && col < bar + 32;
      line[col] = in_bar ? 235 : uint8_t(16 + (col + row + int(frame)) % 200);
    }
  }
  uint8_t* uv = y + size_t(width) * height;
  for (int row = 0; row < height / 2; ++row) {
    uint8_t* line = uv + size_t(row) * width;
    for (int col = 0; col < width; col += 2) {
      line[col] = uint8_t(64 + (row + int(frame)) % 128);
      line[col + 1] = uint8_t(192 - col * 128 / width);
    }
  }
}

}  // namespace coop::video
