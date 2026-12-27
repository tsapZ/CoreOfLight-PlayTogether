// The H.264 encoder: the graphics card's hardware MFT (asynchronous, D3D11 NV12 textures) when there is
// one, else Microsoft's software MFT (synchronous, NV12 in system memory).
#include "video/h264.h"

#include "video/mf_util.h"

#include <d3d11_4.h>
#include <dxgi1_2.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>

namespace coop::video {

using namespace mf;

namespace {

// Collects an asynchronous MFT's events (METransformNeedInput, METransformHaveOutput, ...) on Media
// Foundation's work queue, so Encode can wait for one with a timeout.
class EventQueue final : public IMFAsyncCallback {
 public:
  explicit EventQueue(IMFMediaEventGenerator* gen) : gen_(gen) {}

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFAsyncCallback)) {
      *ppv = static_cast<IMFAsyncCallback*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG n = --refs_;
    if (n == 0) delete this;
    return n;
  }
  STDMETHODIMP GetParameters(DWORD*, DWORD*) override { return E_NOTIMPL; }
  STDMETHODIMP Invoke(IMFAsyncResult* result) override {
    ComPtr<IMFMediaEvent> event;
    const HRESULT hr = gen_->EndGetEvent(result, &event);
    MediaEventType type = MEUnknown;
    if (SUCCEEDED(hr)) event->GetType(&type);
    {
      std::lock_guard lock(mutex_);
      if (FAILED(hr)) {
        ended_ = true;
      } else {
        events_.push_back(type);
      }
    }
    cv_.notify_all();
    if (SUCCEEDED(hr) && !stopping_) gen_->BeginGetEvent(this, nullptr);
    return S_OK;
  }

  bool Start() { return SUCCEEDED(gen_->BeginGetEvent(this, nullptr)); }
  void Stop() { stopping_ = true; }

  // The next event, or false after the timeout or when the MFT stopped sending them.
  bool Next(MediaEventType& type, std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    if (!cv_.wait_for(lock, timeout, [&] { return !events_.empty() || ended_; })) return false;
    if (events_.empty()) return false;
    type = events_.front();
    events_.pop_front();
    return true;
  }

 private:
  std::atomic<ULONG> refs_{1};
  ComPtr<IMFMediaEventGenerator> gen_;
  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<MediaEventType> events_;
  bool ended_ = false;
  std::atomic<bool> stopping_{false};
};

// The D3D11 device on the adapter the hardware encoder belongs to; no encoder (nullptr): on the first graphics card.
bool CreateDevice(IMFActivate* activate, ComPtr<ID3D11Device>& device, ComPtr<ID3D11DeviceContext>& context,
                  std::string* error) {
  ComPtr<IDXGIAdapter1> adapter;
  UINT64 luid_value = 0;
  if (activate && SUCCEEDED(activate->GetUINT64(MFT_ENUM_ADAPTER_LUID, &luid_value))) {
    ComPtr<IDXGIFactory1> factory;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
      ComPtr<IDXGIAdapter1> candidate;
      for (UINT i = 0; factory->EnumAdapters1(i, &candidate) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        candidate->GetDesc1(&desc);
        const UINT64 luid = (UINT64(UINT32(desc.AdapterLuid.HighPart)) << 32) | desc.AdapterLuid.LowPart;
        if (luid == luid_value) {
          adapter = candidate;
          break;
        }
        candidate.Reset();
      }
    }
  }
  const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
  CHECK_HR(D3D11CreateDevice(adapter.Get(), adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr,
                             D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2,
                             D3D11_SDK_VERSION, &device, nullptr, &context),
           "D3D11CreateDevice for the encoder");
  ComPtr<ID3D10Multithread> multithread;
  if (SUCCEEDED(device.As(&multithread))) multithread->SetMultithreadProtected(TRUE);
  return true;
}

constexpr int kTextureRing = 4;  // the encoder may still read a texture while the next frame comes

}  // namespace

struct H264Encoder::Impl {
  ComPtr<IMFTransform> mft;
  ComPtr<IMFActivate> activate;  // hardware: shut down at the end
  ComPtr<ICodecAPI> api;
  EncoderSettings settings;
  std::vector<uint8_t> sequence_header;  // SPS + PPS (Annex B) from the output type, if it has them
  std::string refused;                   // tuning settings the encoder refused (SetTypes)
  bool hardware = false;
  // Software
  DWORD output_size = 0;
  bool provides_samples = false;
  // Hardware
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ComPtr<IMFDXGIDeviceManager> manager;
  ComPtr<ID3D11Texture2D> staging;
  ComPtr<ID3D11Texture2D> textures[kTextureRing];
  int next_texture = 0;
  EventQueue* events = nullptr;
  int need_input = 0;

  ~Impl() {
    if (events) {
      events->Stop();
      events->Release();
    }
    if (mft) {
      mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
      mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    }
    mft.Reset();
    if (activate) activate->ShutdownObject();
  }

  bool SetTypes(std::string* error) {
    const auto& s = settings;
    if (api) {
      // Before the media types: some settings only count when set first.
      SetBool(api.Get(), CODECAPI_AVLowLatencyMode, true);
      SetUint(api.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
      SetUint(api.Get(), CODECAPI_AVEncCommonMeanBitRate, ULONG(s.bitrate_kbps) * 1000);
      SetUint(api.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0);
      SetUint(api.Get(), CODECAPI_AVEncMPVGOPSize, ULONG(s.fps) * 10);  // a key frame every 10 s, or on request
      // One reference frame: AMD's encoder wrote max_dec_frame_buffering 4 into the SPS, and Microsoft's
      // decoder then held a frame back (27 ms picture latency at 1080p60 against 7 ms with the
      // software encoder's 1, 2026-11-28).
      SetUint(api.Get(), CODECAPI_AVEncVideoMaxNumRefFrame, 1);
      // The bench's tuning; a refused one is named in refused (the TUNING line).
      const auto tune = [&](const GUID& key, VARIANT value, const char* name) {
        if (FAILED(api->SetValue(&key, &value))) refused += std::string(refused.empty() ? "" : ", ") + name;
      };
      VARIANT v;
      VariantInit(&v);
      if (!s.hevc && (s.profile == 100 || s.profile == 77)) {
        v.vt = VT_BOOL;
        v.boolVal = VARIANT_TRUE;
        tune(CODECAPI_AVEncH264CABACEnable, v, "CABAC");
      }
      v.vt = VT_UI4;
      if (s.vbv_frames > 0) {
        // Bytes for H.264 (Microsoft's CODECAPI_AVEncCommonBufferSize page); one frame at 12 Mbit/s, 60 FPS: 25 KB.
        v.ulVal = ULONG(uint64_t(s.bitrate_kbps) * 1000 / 8 * uint64_t(s.vbv_frames) / uint64_t(s.fps));
        tune(CODECAPI_AVEncCommonBufferSize, v, "BufferSize");
      }
      if (s.quality_vs_speed >= 0) {
        v.ulVal = ULONG(s.quality_vs_speed);
        tune(CODECAPI_AVEncCommonQualityVsSpeed, v, "QualityVsSpeed");
      }
      if (s.min_qp >= 0) {
        v.ulVal = ULONG(s.min_qp);
        tune(CODECAPI_AVEncVideoMinQP, v, "MinQP");
      }
    }
    ComPtr<IMFMediaType> out_type;
    CHECK_HR(MFCreateMediaType(&out_type), "MFCreateMediaType");
    out_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    out_type->SetGUID(MF_MT_SUBTYPE, s.hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264);
    out_type->SetUINT32(MF_MT_AVG_BITRATE, UINT32(s.bitrate_kbps) * 1000);
    out_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    // Baseline (WebRTC's usual 42e0xx) unless the tuning asks for Main or High (CABAC, High: the 8x8 transform).
    out_type->SetUINT32(MF_MT_MPEG2_PROFILE, s.hevc            ? eAVEncH265VProfile_Main_420_8
                                             : s.profile == 100 ? eAVEncH264VProfile_High
                                             : s.profile == 77  ? eAVEncH264VProfile_Main
                                                                : eAVEncH264VProfile_Base);
    MFSetAttributeSize(out_type.Get(), MF_MT_FRAME_SIZE, UINT32(s.width), UINT32(s.height));
    MFSetAttributeRatio(out_type.Get(), MF_MT_FRAME_RATE, UINT32(s.fps), 1);
    MFSetAttributeRatio(out_type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    // An encoder without High or Main (none seen; the default is High since 2026-12-14) gets Baseline instead of
    // falling back to the slower software encoder.
    HRESULT out_hr = mft->SetOutputType(0, out_type.Get(), 0);
    if (FAILED(out_hr) && !s.hevc && s.profile != 66) {
      refused += std::string(refused.empty() ? "" : ", ") + "Profile";
      if (api) SetBool(api.Get(), CODECAPI_AVEncH264CABACEnable, false);  // Baseline has no CABAC
      out_type->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Base);
      out_hr = mft->SetOutputType(0, out_type.Get(), 0);
    }
    CHECK_HR(out_hr, "encoder output type");

    ComPtr<IMFMediaType> in_type;
    CHECK_HR(MFCreateMediaType(&in_type), "MFCreateMediaType");
    in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    in_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    in_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(in_type.Get(), MF_MT_FRAME_SIZE, UINT32(s.width), UINT32(s.height));
    MFSetAttributeRatio(in_type.Get(), MF_MT_FRAME_RATE, UINT32(s.fps), 1);
    MFSetAttributeRatio(in_type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    CHECK_HR(mft->SetInputType(0, in_type.Get(), 0), "encoder input type");

    ComPtr<IMFMediaType> current;
    if (SUCCEEDED(mft->GetOutputCurrentType(0, &current))) {
      UINT32 size = 0;
      if (SUCCEEDED(current->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &size)) && size > 0) {
        sequence_header.resize(size);
        current->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, sequence_header.data(), size, nullptr);
      }
    }
    MFT_OUTPUT_STREAM_INFO info{};
    CHECK_HR(mft->GetOutputStreamInfo(0, &info), "encoder stream info");
    output_size = info.cbSize ? info.cbSize : DWORD(s.width * s.height * 3 / 2);
    provides_samples = (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;
    return true;
  }

  // The index-th hardware encoder in the system's order; `listed` says how many there are.
  bool OpenHardware(UINT32 index, UINT32* listed, std::string* error, std::string& name) {
    MFT_REGISTER_TYPE_INFO in_info{MFMediaType_Video, MFVideoFormat_NV12};
    MFT_REGISTER_TYPE_INFO out_info{MFMediaType_Video, settings.hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264};
    IMFActivate** list = nullptr;
    UINT32 count = 0;
    CHECK_HR(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, &in_info,
                       &out_info, &list, &count),
             "MFTEnumEx");
    for (UINT32 i = 0; i < count; ++i) {
      if (i == index) activate = list[i];
      list[i]->Release();
    }
    CoTaskMemFree(list);
    *listed = count;
    if (!activate) {
      if (error) *error = settings.hevc ? "no hardware HEVC encoder" : "no hardware H.264 encoder";
      return false;
    }
    wchar_t* friendly = nullptr;
    UINT32 len = 0;
    if (SUCCEEDED(activate->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &friendly, &len))) {
      const int n = WideCharToMultiByte(CP_UTF8, 0, friendly, -1, nullptr, 0, nullptr, nullptr);
      std::string utf8(n > 0 ? n - 1 : 0, '\0');
      if (n > 1) WideCharToMultiByte(CP_UTF8, 0, friendly, -1, utf8.data(), n, nullptr, nullptr);
      name = utf8 + " (hardware)";
      CoTaskMemFree(friendly);
    }
    CHECK_HR(activate->ActivateObject(IID_PPV_ARGS(&mft)), "activating the hardware encoder");

    ComPtr<IMFAttributes> attributes;
    CHECK_HR(mft->GetAttributes(&attributes), "encoder attributes");
    CHECK_HR(attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE), "unlocking the asynchronous encoder");
    attributes->SetUINT32(MF_LOW_LATENCY, TRUE);

    if (!CreateDevice(activate.Get(), device, context, error)) return false;
    UINT token = 0;
    CHECK_HR(MFCreateDXGIDeviceManager(&token, &manager), "MFCreateDXGIDeviceManager");
    CHECK_HR(manager->ResetDevice(device.Get(), token), "the DXGI device manager");
    CHECK_HR(mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(manager.Get())),
             "giving the encoder the D3D11 device");

    mft.As(&api);
    if (!SetTypes(error)) return false;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = UINT(settings.width);
    desc.Height = UINT(settings.height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_NV12;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    CHECK_HR(device->CreateTexture2D(&desc, nullptr, &staging), "the NV12 upload texture");
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.CPUAccessFlags = 0;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    for (auto& texture : textures) {
      if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) {
        desc.BindFlags = 0;  // a driver without NV12 render targets
        CHECK_HR(device->CreateTexture2D(&desc, nullptr, &texture), "the NV12 encoder texture");
      }
    }

    ComPtr<IMFMediaEventGenerator> generator;
    CHECK_HR(mft.As(&generator), "the encoder's events");
    events = new EventQueue(generator.Get());
    CHECK_HR(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0), "starting the encoder");
    CHECK_HR(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0), "starting the stream");
    if (!events->Start()) {
      if (error) *error = "the encoder sends no events";
      return false;
    }
    hardware = true;
    return true;
  }

  bool OpenSoftware(std::string* error, std::string& name) {
    if (settings.hevc) {
      if (error) *error = "HEVC needs the card's encoder (Windows has no software one)";
      return false;
    }
    CHECK_HR(CoCreateInstance(CLSID_CMSH264EncoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mft)),
             "the Microsoft H.264 encoder");
    name = "Microsoft H.264 encoder (software)";
    mft.As(&api);
    if (!SetTypes(error)) return false;
    mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    // The game's picture comes as a texture: converted on the graphics card as for its own encoder, then read back
    // (EncodeTexture). Without a card that can, test pictures still work and device() stays nullptr.
    if (!MakeReadback()) {
      staging.Reset();
      for (auto& texture : textures) texture.Reset();
      context.Reset();
      device.Reset();
    }
    return true;
  }

  // Software: a device on the first graphics card, the NV12 textures the converter draws into, one to read them from.
  bool MakeReadback() {
    if (!CreateDevice(nullptr, device, context, nullptr)) return false;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = UINT(settings.width);
    desc.Height = UINT(settings.height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_NV12;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return false;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.CPUAccessFlags = 0;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    for (auto& texture : textures) {
      if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) return false;
    }
    return true;
  }

  // The converted picture into memory, rows packed as EncodeSoftware wants them. Waits for the card.
  bool Download(ID3D11Texture2D* source, std::vector<uint8_t>& nv12, std::string* error) {
    context->CopyResource(staging.Get(), source);
    D3D11_MAPPED_SUBRESOURCE map{};
    CHECK_HR(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "reading the picture back");
    const size_t w = size_t(settings.width), h = size_t(settings.height);
    nv12.resize(w * h * 3 / 2);
    const auto* src = static_cast<const uint8_t*>(map.pData);
    for (size_t row = 0; row < h; ++row) std::memcpy(nv12.data() + row * w, src + row * map.RowPitch, w);
    // The chroma plane starts RowPitch * Height in, as in Upload.
    const uint8_t* uv = src + size_t(map.RowPitch) * h;
    for (size_t row = 0; row < h / 2; ++row) std::memcpy(nv12.data() + (h + row) * w, uv + row * map.RowPitch, w);
    context->Unmap(staging.Get(), 0);
    return true;
  }
  std::vector<uint8_t> readback;

  // One output sample into `out`, with the sequence header in front of a key frame that lacks it.
  bool TakeOutput(std::vector<EncodedFrame>& out, std::string* error) {
    MFT_OUTPUT_DATA_BUFFER output{};
    ComPtr<IMFSample> own_sample;
    ComPtr<IMFMediaBuffer> own_buffer;
    if (!provides_samples) {
      if (!MakeSample(output_size, own_sample, own_buffer)) {
        if (error) *error = "encoder output buffer";
        return false;
      }
      output.pSample = own_sample.Get();
    }
    DWORD status = 0;
    const HRESULT hr = mft->ProcessOutput(0, 1, &output, &status);
    if (output.pEvents) output.pEvents->Release();
    if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return true;
    if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
      // A hardware encoder may settle its output type only now: take it again.
      ComPtr<IMFMediaType> type;
      if (SUCCEEDED(mft->GetOutputAvailableType(0, 0, &type))) mft->SetOutputType(0, type.Get(), 0);
      return true;
    }
    CHECK_HR(hr, "encoder ProcessOutput");
    IMFSample* produced = output.pSample;
    EncodedFrame frame;
    const bool copied = CopyOut(produced, frame.data);
    UINT32 clean = 0;
    frame.key_frame = SUCCEEDED(produced->GetUINT32(MFSampleExtension_CleanPoint, &clean)) && clean;
    LONGLONG when = 0;
    if (SUCCEEDED(produced->GetSampleTime(&when))) frame.time_100ns = when;
    if (provides_samples) produced->Release();
    if (!copied) {
      if (error) *error = "encoder output copy";
      return false;
    }
    DropNalType(frame.data, settings.hevc ? 38 : 12, settings.hevc);  // filler data (see DropNalType)
    // The sequence header only when the key frame lacks one (AMD's carries its own after an AUD): H.264's SPS (7),
    // H.265's VPS (32).
    if (frame.key_frame && !HasNalType(frame.data, settings.hevc ? 32 : 7, settings.hevc) && !sequence_header.empty()) {
      frame.data.insert(frame.data.begin(), sequence_header.begin(), sequence_header.end());
    }
    if (!frame.data.empty()) out.push_back(std::move(frame));
    return true;
  }

  bool Upload(const uint8_t* nv12, ID3D11Texture2D* target, std::string* error) {
    D3D11_MAPPED_SUBRESOURCE map{};
    CHECK_HR(context->Map(staging.Get(), 0, D3D11_MAP_WRITE, 0, &map), "mapping the upload texture");
    const int w = settings.width, h = settings.height;
    auto* dst = static_cast<uint8_t*>(map.pData);
    for (int row = 0; row < h; ++row) std::memcpy(dst + size_t(row) * map.RowPitch, nv12 + size_t(row) * w, w);
    // NV12 in a mapped D3D11 texture: the chroma plane starts RowPitch * Height in.
    uint8_t* uv = dst + size_t(map.RowPitch) * h;
    const uint8_t* src_uv = nv12 + size_t(w) * h;
    for (int row = 0; row < h / 2; ++row) std::memcpy(uv + size_t(row) * map.RowPitch, src_uv + size_t(row) * w, w);
    context->Unmap(staging.Get(), 0);
    context->CopyResource(target, staging.Get());
    return true;
  }

  // Waits until the encoder asks for input (it may hand out finished frames meanwhile), then the next
  // NV12 texture of the ring to fill.
  ID3D11Texture2D* NextTexture(std::vector<EncodedFrame>& out, std::string* error) {
    using namespace std::chrono_literals;
    while (need_input == 0) {
      MediaEventType type;
      if (!events->Next(type, 1000ms)) {
        if (error) *error = "the hardware encoder asks for no input";
        return nullptr;
      }
      if (type == METransformNeedInput) ++need_input;
      if (type == METransformHaveOutput && !TakeOutput(out, error)) return nullptr;
    }
    ID3D11Texture2D* texture = textures[next_texture].Get();
    next_texture = (next_texture + 1) % kTextureRing;
    return texture;
  }

  bool EncodeHardware(const uint8_t* nv12, int64_t time_100ns, std::vector<EncodedFrame>& out, std::string* error) {
    ID3D11Texture2D* texture = NextTexture(out, error);
    if (!texture || !Upload(nv12, texture, error)) return false;
    return Submit(texture, time_100ns, out, error);
  }

  // BGRA -> NV12 on the GPU: the D3D11 video processor, its views made for this source size.
  ComPtr<ID3D11VideoDevice> video_device;
  ComPtr<ID3D11VideoContext> video_context;
  ComPtr<ID3D11VideoProcessorEnumerator> vp_enum;
  ComPtr<ID3D11VideoProcessor> vp;
  ComPtr<ID3D11VideoProcessorOutputView> vp_out[kTextureRing];
  int vp_src_w = 0, vp_src_h = 0;

  bool PrepareConverter(int src_tex_w, int src_tex_h, std::string* error) {
    if (vp && src_tex_w == vp_src_w && src_tex_h == vp_src_h) return true;
    if (!video_device) {
      CHECK_HR(device.As(&video_device), "the D3D11 video device");
      CHECK_HR(context.As(&video_context), "the D3D11 video context");
    }
    for (auto& view : vp_out) view.Reset();
    vp.Reset();
    vp_enum.Reset();
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputWidth = UINT(src_tex_w);
    content.InputHeight = UINT(src_tex_h);
    content.OutputWidth = UINT(settings.width);
    content.OutputHeight = UINT(settings.height);
    content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    CHECK_HR(video_device->CreateVideoProcessorEnumerator(&content, &vp_enum), "the video processor enumerator");
    CHECK_HR(video_device->CreateVideoProcessor(vp_enum.Get(), 0, &vp), "the video processor");
    for (int i = 0; i < kTextureRing; ++i) {
      D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC out_desc{};
      out_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
      CHECK_HR(video_device->CreateVideoProcessorOutputView(textures[i].Get(), vp_enum.Get(), &out_desc, &vp_out[i]),
               "the NV12 output view (the encoder textures need render-target binding)");
    }
    video_context->VideoProcessorSetStreamAutoProcessingMode(vp.Get(), 0, FALSE);
    vp_src_w = src_tex_w;
    vp_src_h = src_tex_h;
    return true;
  }

  bool EncodeTexture(ID3D11Texture2D* bgra, int src_x, int src_y, int src_w, int src_h, int64_t time_100ns,
                     std::vector<EncodedFrame>& out, std::string* error) {
    D3D11_TEXTURE2D_DESC desc{};
    bgra->GetDesc(&desc);
    if (!PrepareConverter(int(desc.Width), int(desc.Height), error)) return false;
    // Software: one texture is enough, it is read back before the next frame.
    const int index = hardware ? next_texture : 0;
    ID3D11Texture2D* texture = hardware ? NextTexture(out, error) : textures[0].Get();
    if (!texture) return false;
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC in_desc{};
    in_desc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11VideoProcessorInputView> input;
    CHECK_HR(video_device->CreateVideoProcessorInputView(bgra, vp_enum.Get(), &in_desc, &input),
             "the captured frame's input view");
    // The window's picture as large as fits into the stream, aspect kept, black around it.
    const int w = settings.width, h = settings.height;
    int dw = w, dh = int(int64_t(w) * src_h / std::max(1, src_w));
    if (dh > h) {
      dh = h;
      dw = int(int64_t(h) * src_w / std::max(1, src_h));
    }
    const RECT src{src_x, src_y, src_x + src_w, src_y + src_h};
    const RECT dst{(w - dw) / 2, (h - dh) / 2, (w - dw) / 2 + dw, (h - dh) / 2 + dh};
    const RECT target{0, 0, w, h};
    video_context->VideoProcessorSetStreamSourceRect(vp.Get(), 0, TRUE, &src);
    video_context->VideoProcessorSetStreamDestRect(vp.Get(), 0, TRUE, &dst);
    video_context->VideoProcessorSetOutputTargetRect(vp.Get(), TRUE, &target);
    D3D11_VIDEO_COLOR black{};
    // As RGB, like the viewer's: a player's driver took the YCbCr black (0.06, 0.5, 0.5) for RGB, and the bars were teal.
    black.RGBA = {0.0f, 0.0f, 0.0f, 1.0f};
    video_context->VideoProcessorSetOutputBackgroundColor(vp.Get(), FALSE, &black);
    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.pInputSurface = input.Get();
    CHECK_HR(video_context->VideoProcessorBlt(vp.Get(), vp_out[index].Get(), 0, 1, &stream), "BGRA to NV12");
    if (!hardware) return Download(texture, readback, error) && EncodeSoftware(readback.data(), time_100ns, out, error);
    return Submit(texture, time_100ns, out, error);
  }

  bool Submit(ID3D11Texture2D* texture, int64_t time_100ns, std::vector<EncodedFrame>& out, std::string* error) {
    using namespace std::chrono_literals;
    ComPtr<IMFMediaBuffer> buffer;
    CHECK_HR(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), texture, 0, FALSE, &buffer), "the frame's buffer");
    ComPtr<IMFSample> sample;
    CHECK_HR(MFCreateSample(&sample), "MFCreateSample");
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(time_100ns);
    sample->SetSampleDuration(10'000'000 / settings.fps);
    CHECK_HR(mft->ProcessInput(0, sample.Get(), 0), "encoder ProcessInput");
    --need_input;
    // This frame's output, or whatever comes within a short wait: a pipelining encoder hands the
    // frame out on a later call, and the frame rate must not wait for it.
    const auto deadline = std::chrono::steady_clock::now() + 20ms;
    const size_t before = out.size();
    while (out.size() == before) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
      MediaEventType type;
      if (left.count() <= 0 || !events->Next(type, left)) break;
      if (type == METransformNeedInput) ++need_input;
      if (type == METransformHaveOutput && !TakeOutput(out, error)) return false;
    }
    return true;
  }

  bool EncodeSoftware(const uint8_t* nv12, int64_t time_100ns, std::vector<EncodedFrame>& out, std::string* error) {
    const size_t frame_size = size_t(settings.width) * settings.height * 3 / 2;
    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> buffer;
    if (!MakeSample(frame_size, sample, buffer) || !CopyIn(buffer.Get(), nv12, frame_size)) {
      if (error) *error = "encoder input buffer";
      return false;
    }
    sample->SetSampleTime(time_100ns);
    sample->SetSampleDuration(10'000'000 / settings.fps);
    CHECK_HR(mft->ProcessInput(0, sample.Get(), 0), "encoder ProcessInput");
    for (;;) {
      const size_t before = out.size();
      if (!TakeOutput(out, error)) return false;
      if (out.size() == before) break;  // NEED_MORE_INPUT
    }
    return true;
  }
};

H264Encoder::H264Encoder() = default;
std::string H264Encoder::refused() const { return impl_ ? impl_->refused : std::string(); }
H264Encoder::~H264Encoder() = default;

bool H264Encoder::Open(const EncoderSettings& s, std::string* error) {
  if (s.hardware) {
    // Every hardware encoder in the list: with two graphics cards the first one's can be the one that doesn't open.
    std::string hw_error;
    UINT32 listed = 1;
    for (UINT32 i = 0; i < listed; ++i) {
      impl_ = std::make_unique<Impl>();
      impl_->settings = s;
      std::string one_error;
      if (impl_->OpenHardware(i, &listed, &one_error, name_)) return true;
      hw_error += (hw_error.empty() ? "" : "; ") + one_error;
      impl_.reset();
    }
    // No usable hardware encoder: the software one, and say why in the name.
    std::string software_name;
    impl_ = std::make_unique<Impl>();
    impl_->settings = s;
    if (!impl_->OpenSoftware(error, software_name)) return false;
    name_ = software_name + "; hardware: " + hw_error;
    return true;
  }
  impl_ = std::make_unique<Impl>();
  impl_->settings = s;
  return impl_->OpenSoftware(error, name_);
}

void H264Encoder::ForceKeyFrame() {
  if (impl_ && impl_->api) SetUint(impl_->api.Get(), CODECAPI_AVEncVideoForceKeyFrame, 1);
}

bool H264Encoder::SetBitrate(int kbps) {
  if (!impl_ || !impl_->api || kbps <= 0) return false;
  VARIANT v;
  VariantInit(&v);
  v.vt = VT_UI4;
  v.ulVal = ULONG(kbps) * 1000;
  if (FAILED(impl_->api->SetValue(&CODECAPI_AVEncCommonMeanBitRate, &v))) return false;
  const EncoderSettings& s = impl_->settings;
  if (s.vbv_frames > 0) {
    // The buffer in frames stays the same, so its bytes follow the rate (a refusal keeps the old one).
    v.ulVal = ULONG(uint64_t(kbps) * 1000 / 8 * uint64_t(s.vbv_frames) / uint64_t(s.fps));
    impl_->api->SetValue(&CODECAPI_AVEncCommonBufferSize, &v);
  }
  impl_->settings.bitrate_kbps = kbps;
  return true;
}

bool H264Encoder::EncodeTexture(ID3D11Texture2D* bgra, int src_x, int src_y, int src_width, int src_height,
                                int64_t time_100ns, std::vector<EncodedFrame>& out, std::string* error) {
  out.clear();
  if (!impl_ || !impl_->device) {
    if (error) *error = "no graphics card to convert the picture on";
    return false;
  }
  return impl_->EncodeTexture(bgra, src_x, src_y, src_width, src_height, time_100ns, out, error);
}

ID3D11Device* H264Encoder::device() const { return impl_ ? impl_->device.Get() : nullptr; }

bool H264Encoder::Encode(const uint8_t* nv12, int64_t time_100ns, std::vector<EncodedFrame>& out, std::string* error) {
  out.clear();
  return impl_->hardware ? impl_->EncodeHardware(nv12, time_100ns, out, error)
                         : impl_->EncodeSoftware(nv12, time_100ns, out, error);
}

}  // namespace coop::video
