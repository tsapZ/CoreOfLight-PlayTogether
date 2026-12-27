#include "audio/audio.h"

#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <windows.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <opus.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace coop::audio {

namespace {

std::string Hr(const char* what, HRESULT hr) {
  char buf[128];
  std::snprintf(buf, sizeof buf, "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
  return buf;
}

WAVEFORMATEX Pcm16() {
  WAVEFORMATEX f{};
  f.wFormatTag = WAVE_FORMAT_PCM;
  f.nChannels = kChannels;
  f.nSamplesPerSec = kRate;
  f.wBitsPerSample = 16;
  f.nBlockAlign = f.nChannels * f.wBitsPerSample / 8;
  f.nAvgBytesPerSec = f.nSamplesPerSec * f.nBlockAlign;
  return f;
}

// ActivateAudioInterfaceAsync's completion: hands the activated IAudioClient over.
class Activation : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                                       Microsoft::WRL::FtmBase, IActivateAudioInterfaceCompletionHandler> {
 public:
  Activation() { done_ = CreateEventW(nullptr, TRUE, FALSE, nullptr); }
  ~Activation() override { CloseHandle(done_); }
  STDMETHODIMP ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
    HRESULT activate_hr = E_FAIL;
    ComPtr<IUnknown> unknown;
    result_ = operation->GetActivateResult(&activate_hr, &unknown);
    if (SUCCEEDED(result_)) result_ = activate_hr;
    if (SUCCEEDED(result_)) result_ = unknown.As(&client_);
    SetEvent(done_);
    return S_OK;
  }
  HANDLE done() const { return done_; }
  HRESULT result() const { return result_; }
  ComPtr<IAudioClient> client() const { return client_; }

 private:
  HANDLE done_;
  HRESULT result_ = E_PENDING;
  ComPtr<IAudioClient> client_;
};

}  // namespace

uint32_t FindProcess(const std::string& exe_name) {
  std::wstring name(exe_name.begin(), exe_name.end());
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return 0;
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof entry;
  uint32_t found = 0;
  for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry)) {
    if (_wcsicmp(entry.szExeFile, name.c_str()) == 0) {
      found = entry.th32ProcessID;
      break;
    }
  }
  CloseHandle(snapshot);
  return found;
}

// --- Process loopback -------------------------------------------------------------------------

struct ProcessLoopback::Impl {
  ComPtr<IAudioClient> client;
  ComPtr<IAudioCaptureClient> capture;
  HANDLE event = nullptr;
  std::thread thread;
  std::atomic<bool> stop{false};
  Callback callback;

  void Run() {
    std::vector<int16_t> silence;
    while (!stop) {
      if (WaitForSingleObject(event, 100) != WAIT_OBJECT_0) continue;
      UINT32 packet = 0;
      while (SUCCEEDED(capture->GetNextPacketSize(&packet)) && packet > 0) {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        if (FAILED(capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
        if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
          silence.assign(size_t(frames) * kChannels, 0);
          callback(silence.data(), int(frames));
        } else {
          callback(reinterpret_cast<const int16_t*>(data), int(frames));
        }
        capture->ReleaseBuffer(frames);
      }
    }
  }
};

ProcessLoopback::ProcessLoopback() : impl_(std::make_unique<Impl>()) {}
ProcessLoopback::~ProcessLoopback() { Stop(); }

bool ProcessLoopback::Start(uint32_t pid, Callback callback, std::string* error) {
  impl_->callback = std::move(callback);
  AUDIOCLIENT_ACTIVATION_PARAMS params{};
  params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
  params.ProcessLoopbackParams.TargetProcessId = pid;
  params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
  PROPVARIANT activation{};
  activation.vt = VT_BLOB;
  activation.blob.cbSize = sizeof params;
  activation.blob.pBlobData = reinterpret_cast<BYTE*>(&params);
  auto handler = Microsoft::WRL::Make<Activation>();
  ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
  HRESULT hr = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &activation,
                                           handler.Get(), &operation);
  if (FAILED(hr)) {
    if (error) *error = Hr("process loopback (Windows 10 2004 or later)", hr);
    return false;
  }
  WaitForSingleObject(handler->done(), 5000);
  if (FAILED(handler->result())) {
    if (error) *error = Hr("activating the process loopback", handler->result());
    return false;
  }
  impl_->client = handler->client();
  WAVEFORMATEX format = Pcm16();
  hr = impl_->client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                 AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                     AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,
                                 200000, 0, &format, nullptr);  // 20 ms buffer
  if (FAILED(hr)) {
    if (error) *error = Hr("the loopback's format", hr);
    return false;
  }
  impl_->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  impl_->client->SetEventHandle(impl_->event);
  hr = impl_->client->GetService(IID_PPV_ARGS(&impl_->capture));
  if (FAILED(hr)) {
    if (error) *error = Hr("the capture client", hr);
    return false;
  }
  hr = impl_->client->Start();
  if (FAILED(hr)) {
    if (error) *error = Hr("starting the loopback", hr);
    return false;
  }
  impl_->thread = std::thread([this] { impl_->Run(); });
  return true;
}

void ProcessLoopback::Stop() {
  impl_->stop = true;
  if (impl_->thread.joinable()) impl_->thread.join();
  if (impl_->client) impl_->client->Stop();
  if (impl_->event) {
    CloseHandle(impl_->event);
    impl_->event = nullptr;
  }
}

// --- Opus -------------------------------------------------------------------------------------

OpusEncoder::~OpusEncoder() {
  if (enc_) opus_encoder_destroy(static_cast<::OpusEncoder*>(enc_));
}

bool OpusEncoder::Open(int bitrate, std::string* error) {
  int err = 0;
  // RESTRICTED_LOWDELAY: no speech-mode lookahead, the lowest delay Opus has (about 5 ms + the frame).
  auto* enc = opus_encoder_create(kRate, kChannels, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
  if (!enc || err != OPUS_OK) {
    if (error) *error = "opus_encoder_create failed";
    return false;
  }
  opus_encoder_ctl(enc, OPUS_SET_BITRATE(bitrate));
  opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
  opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(5));
  enc_ = enc;
  return true;
}

bool OpusEncoder::Encode(const int16_t* frame, std::vector<uint8_t>& packet) {
  packet.resize(1500);
  const int n = opus_encode(static_cast<::OpusEncoder*>(enc_), frame, kFrameSamples, packet.data(),
                            opus_int32(packet.size()));
  if (n < 0) return false;
  packet.resize(size_t(n));
  return true;
}

OpusDecoder::~OpusDecoder() {
  if (dec_) opus_decoder_destroy(static_cast<::OpusDecoder*>(dec_));
}

bool OpusDecoder::Open(std::string* error) {
  int err = 0;
  auto* dec = opus_decoder_create(kRate, kChannels, &err);
  if (!dec || err != OPUS_OK) {
    if (error) *error = "opus_decoder_create failed";
    return false;
  }
  dec_ = dec;
  return true;
}

bool OpusDecoder::Decode(const uint8_t* packet, size_t size, std::vector<int16_t>& pcm) {
  pcm.resize(size_t(kFrameSamples) * 6 * kChannels);  // up to 60 ms
  const int n = opus_decode(static_cast<::OpusDecoder*>(dec_), size ? packet : nullptr, opus_int32(size), pcm.data(),
                            kFrameSamples * 6, 0);
  if (n < 0) return false;
  pcm.resize(size_t(n) * kChannels);
  return true;
}

// --- Player -----------------------------------------------------------------------------------

struct Player::Impl {
  ComPtr<IAudioClient> client;
  ComPtr<IAudioRenderClient> render;
  HANDLE event = nullptr;
  UINT32 buffer_frames = 0;
  std::thread thread;
  std::atomic<bool> stop{false};
  std::mutex mutex;
  std::deque<int16_t> queue;  // interleaved stereo

  void Run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (!stop) {
      if (WaitForSingleObject(event, 100) != WAIT_OBJECT_0) continue;
      UINT32 padding = 0;
      if (FAILED(client->GetCurrentPadding(&padding))) continue;
      const UINT32 frames = buffer_frames - padding;
      if (frames == 0) continue;
      BYTE* data = nullptr;
      if (FAILED(render->GetBuffer(frames, &data))) continue;
      auto* out = reinterpret_cast<int16_t*>(data);
      std::lock_guard lock(mutex);
      // Keep the queue short: more than 60 ms waiting means the network caught up, drop the oldest.
      const size_t max_queue = size_t(kRate / 1000 * 60) * kChannels;
      while (queue.size() > max_queue) queue.pop_front();
      for (UINT32 i = 0; i < frames * kChannels; ++i) {
        if (queue.empty()) {
          out[i] = 0;
        } else {
          out[i] = queue.front();
          queue.pop_front();
        }
      }
      render->ReleaseBuffer(frames, 0);
    }
    CoUninitialize();
  }
};

Player::Player() : impl_(std::make_unique<Impl>()) {}
Player::~Player() { Stop(); }

bool Player::Start(std::string* error) {
  ComPtr<IMMDeviceEnumerator> enumerator;
  HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
  ComPtr<IMMDevice> device;
  if (SUCCEEDED(hr)) hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
  if (SUCCEEDED(hr)) hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &impl_->client);
  if (FAILED(hr)) {
    if (error) *error = Hr("the speakers", hr);
    return false;
  }
  WAVEFORMATEX format = Pcm16();
  hr = impl_->client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                 AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                     AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                 200000, 0, &format, nullptr);
  if (FAILED(hr)) {
    if (error) *error = Hr("the speakers' format", hr);
    return false;
  }
  impl_->client->GetBufferSize(&impl_->buffer_frames);
  impl_->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  impl_->client->SetEventHandle(impl_->event);
  hr = impl_->client->GetService(IID_PPV_ARGS(&impl_->render));
  if (SUCCEEDED(hr)) hr = impl_->client->Start();
  if (FAILED(hr)) {
    if (error) *error = Hr("starting the speakers", hr);
    return false;
  }
  impl_->thread = std::thread([this] { impl_->Run(); });
  return true;
}

void Player::Push(const int16_t* samples, int frames) {
  std::lock_guard lock(impl_->mutex);
  impl_->queue.insert(impl_->queue.end(), samples, samples + size_t(frames) * kChannels);
}

void Player::Stop() {
  impl_->stop = true;
  if (impl_->thread.joinable()) impl_->thread.join();
  if (impl_->client) impl_->client->Stop();
  if (impl_->event) {
    CloseHandle(impl_->event);
    impl_->event = nullptr;
  }
}

void FillTone(uint64_t frame_index, std::vector<int16_t>& frame) {
  frame.resize(size_t(kFrameSamples) * kChannels);
  const double step = 2.0 * 3.14159265358979 * 440.0 / kRate;
  for (int i = 0; i < kFrameSamples; ++i) {
    const double t = double(frame_index * kFrameSamples + uint64_t(i));
    const auto v = int16_t(std::sin(t * step) * 6000.0);
    frame[size_t(i) * 2] = v;
    frame[size_t(i) * 2 + 1] = v;
  }
}

}  // namespace coop::audio
