// H.264 through Windows Media Foundation: an encoder for the host's picture and a decoder for the
// guest. The encoder is the graphics card's own (NVIDIA, AMD, Intel hardware MFT, fed D3D11 NV12
// textures) or Microsoft's software one (NV12 in system memory); the decoder is Microsoft's
// software decoder for now.
// On Linux only the decoder, through the system's libavcodec (decoder_ffmpeg.cpp).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct ID3D11Device;
struct IMFDXGIDeviceManager;
struct ID3D11Texture2D;

namespace coop::video {

// Whether a decoder on the graphics card hands its picture over in memory, so it needs nothing of the window's
// (Linux); on Windows it works on the viewer's device (Viewer::device_manager).
#ifdef _WIN32
inline constexpr bool kCardReadsBack = false;
#else
inline constexpr bool kCardReadsBack = true;
#endif

// MFStartup / MFShutdown for the process; true when Media Foundation is there (not on Windows N
// without the Media Feature Pack).
bool StartMediaFoundation(std::string* error);
void StopMediaFoundation();

struct EncoderSettings {
  int width = 1280;
  int height = 720;
  int fps = 60;
  int bitrate_kbps = 8000;
  bool hardware = true;  // the graphics card's encoder if there is one, else the software one
  // Tuning (the quality bench, 2026-12-13/14: the 60 FPS game clip, VMAF against the source).
  // High: about 1-2 VMAF over Baseline at the same rate (4 Mbit/s: 89.1 against 87.2, 2 frames' buffer 88.6 against
  // 86.5) with fewer bits sent; decoding takes about 0.3 ms longer. An encoder that refuses it gets Baseline.
  int profile = 100;          // H.264 profile_idc: 66 Baseline, 77 Main, 100 High (Main/High with CABAC)
  // 2 frames: the encoder's own buffer let key frames and scene cuts reach 236-318 KB, which a line near the stream's
  // rate had to queue for hundreds of ms (a 12 Mbit/s line with a 50 ms queue dropped 5600-8500 packets in 30 s,
  // with 3 frames none); against 3 frames, 0.4 VMAF less but a fifth of the drops on a line with a short (20 ms)
  // queue (78 against 406).
  int vbv_frames = 2;         // the rate control's buffer in frames (0: the encoder's own)
  int quality_vs_speed = -1;  // CODECAPI_AVEncCommonQualityVsSpeed 0..100 (-1: the encoder's own)
  int min_qp = -1;            // CODECAPI_AVEncVideoMinQP (-1: none)
  // H.265 Main instead (the card's encoder only, profile ignored): the bench for now; a guest needs Microsoft's HEVC
  // decoder (the Store's HEVC Video Extensions) to show it.
  bool hevc = false;
};

struct EncodedFrame {
  std::vector<uint8_t> data;  // Annex B: start codes, SPS and PPS before every key frame
  int64_t time_100ns = 0;     // the input frame's time it belongs to
  bool key_frame = false;
};

class H264Encoder {
 public:
  H264Encoder();
  ~H264Encoder();
  bool Open(const EncoderSettings& settings, std::string* error);
  // One NV12 frame (width * height luma, then the interleaved chroma) in; the access units that came
  // out, usually exactly this frame's (low-latency mode). A hardware encoder may hand a frame out one
  // call later; each frame carries its own time.
  bool Encode(const uint8_t* nv12, int64_t time_100ns, std::vector<EncodedFrame>& out, std::string* error);
  // A BGRA texture on device() (a captured window; the src_width x src_height part at src_x, src_y used),
  // scaled into the stream size with its aspect kept and turned into NV12 on the GPU. The software encoder
  // reads it back from there, which waits for the card: a fallback (the card's encoder busy or missing).
  bool EncodeTexture(ID3D11Texture2D* bgra, int src_x, int src_y, int src_width, int src_height,
                     int64_t time_100ns, std::vector<EncodedFrame>& out, std::string* error);
  // The D3D11 device EncodeTexture's pictures have to be on (nullptr: none, only Encode works).
  ID3D11Device* device() const;
  void ForceKeyFrame();
  // A new rate while the stream runs (CODECAPI_AVEncCommonMeanBitRate, with vbv_frames the buffer too); false when
  // the encoder refuses it.
  bool SetBitrate(int kbps);
  std::string name() const { return name_; }
  // The tuning settings the encoder refused (comma-separated, empty when it took them all).
  std::string refused() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::string name_;
};

class H264Decoder {
 public:
  H264Decoder();
  ~H264Decoder();
  // hevc: the system's HEVC decoder (from the Store's HEVC Video Extensions; false with an error when it isn't there).
  // worker_threads above 0: CODECAPI_AVDecNumWorkerThreads (tests: a decoder that works on frames in parallel holds
  // each one back). hardware: the graphics card's video engine decodes (DXVA through a D3D11 device manager), with
  // `manager` when given (the viewer's: the picture then stays on its device, see texture(); everyone else on that
  // device locks it through the manager), else on a device of its own with the picture read back into nv12; a decoder
  // or card that can't is opened in software instead, and hardware_refused() says why.
  bool Open(int width, int height, std::string* error, bool hevc = false, int worker_threads = 0,
            bool hardware = false, IMFDXGIDeviceManager* manager = nullptr);
  const std::string& name() const { return name_; }
  bool hardware() const;
  const std::string& hardware_refused() const { return hardware_refused_; }
  // Opened on a given device: Decode leaves nv12 alone and the last frame is this texture's subresource, kept (out of
  // the decoder's pool) until the next Decode. nullptr otherwise.
  ID3D11Texture2D* texture(unsigned* subresource) const;
  // texture() into memory as NV12 (width x height: the surface's, may be larger than buffer_width/height), for a
  // test's snapshot: slow (a staging copy and a wait for the card), never per frame.
  bool ReadTexture(std::vector<uint8_t>& nv12, int* width, int* height);
  // One Annex B access unit in; got_frame and the NV12 picture when a frame came out, with that
  // picture's own time (a decoder that holds frames back gives an earlier one than the input's).
  bool Decode(const uint8_t* data, size_t size, int64_t time_100ns, std::vector<uint8_t>& nv12, bool& got_frame,
              int64_t& out_time_100ns, std::string* error);
  // The NV12 layout of the pictures (padded: 1080 rows come as 1088).
  int buffer_width() const;
  int buffer_height() const;
  // The part of it to show, as the stream says (1920x1080 of 1920x1088); what Open was given until the first frame.
  int picture_width() const;
  int picture_height() const;

 private:
  bool OpenOne(int width, int height, std::string* error, bool hevc, int worker_threads, bool hardware,
               IMFDXGIDeviceManager* manager);

  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::string name_;
  std::string hardware_refused_;
};

// Whether the system has an HEVC decoder (the Store's HEVC Video Extensions; Windows has none of its own).
bool HevcDecoderAvailable();

// Whether this system can't decode H.264 at all, so no shared game's picture; `package` is then what to install, `why`
// what was missing. Only on Linux: Windows brings its own decoder.
#ifdef _WIN32
inline bool H264DecoderMissing(std::string*, std::string*) { return false; }
#else
bool H264DecoderMissing(std::string* package, std::string* why);
#endif

// A moving test picture: a gradient with a bar that moves every frame, so every frame differs.
void FillTestPattern(int width, int height, uint32_t frame, std::vector<uint8_t>& nv12);

}  // namespace coop::video
