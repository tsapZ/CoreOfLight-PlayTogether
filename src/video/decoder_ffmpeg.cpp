// The guest's decoder on Linux: H.264 and H.265 with the system's own libavcodec (linux/ffmpeg_system.h), on the
// graphics card through VA-API (AMD, Intel) when it can, else in software. Either way the picture comes back as NV12 in
// memory. Every picture leaves with the frame it came with: no frame threads (each one holds a picture back), slices in
// parallel instead.
#include "video/h264.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <iterator>
#include <thread>
#include <utility>

#include "linux/decoder_package.h"
#include "linux/ffmpeg_system.h"

namespace coop::video {
namespace {

using ffmpeg::Load;

std::string Reason(int code) {
  char text[64] = {};
  Load().av_strerror(code, text, sizeof(text));
  return text;
}

// The formats by their names: the numbers are each version's own.
struct Formats {
  int nv12, yuv420p, yuvj420p, vaapi;
};
const Formats& Known() {
  static const Formats formats{Load().av_get_pix_fmt("nv12"), Load().av_get_pix_fmt("yuv420p"), Load().av_get_pix_fmt("yuvj420p"),
                               Load().av_get_pix_fmt("vaapi")};
  return formats;
}

// libavcodec's own decoder, which VA-API works through too; the system may have others under the same format (a camera
// chip's, Cisco's), and Fedora's ffmpeg-free only those.
const ffmpeg::Codec* Decoder(bool hevc) {
  return Load().version ? Load().avcodec_find_decoder_by_name(hevc ? "hevc" : "h264") : nullptr;
}

// The planes of an NV12 or YUV 4:2:0 frame, one behind the other without gaps. False: another format.
bool CopyOut(const ffmpeg::Frame* frame, std::vector<uint8_t>& nv12) {
  const int width = frame->width & ~1, height = frame->height & ~1;
  nv12.resize(size_t(width) * height * 3 / 2);
  uint8_t* to = nv12.data();
  for (int row = 0; row < height; ++row, to += width) std::memcpy(to, frame->data[0] + ptrdiff_t(row) * frame->linesize[0], size_t(width));
  if (frame->format == Known().nv12) {
    for (int row = 0; row < height / 2; ++row, to += width) {
      std::memcpy(to, frame->data[1] + ptrdiff_t(row) * frame->linesize[1], size_t(width));
    }
    return true;
  }
  if (frame->format != Known().yuv420p && frame->format != Known().yuvj420p) return false;
  for (int row = 0; row < height / 2; ++row, to += width) {
    const uint8_t* u = frame->data[1] + ptrdiff_t(row) * frame->linesize[1];
    const uint8_t* v = frame->data[2] + ptrdiff_t(row) * frame->linesize[2];
    for (int col = 0; col < width / 2; ++col) {
      to[2 * col] = u[col];
      to[2 * col + 1] = v[col];
    }
  }
  return true;
}

}  // namespace

bool StartMediaFoundation(std::string*) { return true; }
void StopMediaFoundation() {}

bool HevcDecoderAvailable() { return Decoder(true) != nullptr; }

bool H264DecoderMissing(std::string* package, std::string* why) {
  if (Decoder(false)) return false;
  std::ifstream file("/etc/os-release");
  *package = DecoderPackage({std::istreambuf_iterator<char>(file), {}});
  *why = Load().version ? "libavcodec.so." + std::to_string(Load().version) + " is built without H.264" : Load().why;
  return true;
}

struct H264Decoder::Impl {
  ffmpeg::Context* codec = nullptr;
  ffmpeg::Buffer* card = nullptr;
  ffmpeg::Frame* frame = nullptr;
  ffmpeg::Frame* in_memory = nullptr;  // the card's picture read back
  ffmpeg::Packet* packet = nullptr;
  bool on_card = false;
  int width = 0, height = 0;

  ~Impl() { Close(); }
  void Close() {
    on_card = false;
    if (!Load().version) return;
    Load().avcodec_free_context(&codec);
    Load().av_buffer_unref(&card);
    Load().av_frame_free(&frame);
    Load().av_frame_free(&in_memory);
    Load().av_packet_free(&packet);
  }
};

H264Decoder::H264Decoder() : impl_(std::make_unique<Impl>()) {}
H264Decoder::~H264Decoder() = default;

bool H264Decoder::OpenOne(int width, int height, std::string* error, bool hevc, int worker_threads, bool hardware,
                          IMFDXGIDeviceManager*) {
  impl_->Close();
  const ffmpeg::Library& av = Load();
  const ffmpeg::Codec* decoder = Decoder(hevc);
  if (!decoder) {
    if (error) *error = hevc ? "no HEVC decoder" : "no H.264 decoder";
    return false;
  }
  if (hardware) {
    int type = 0;  // 0: none (more)
    while ((type = av.av_hwdevice_iterate_types(type)) != 0 && std::strcmp(av.av_hwdevice_get_type_name(type), "vaapi") != 0) {
    }
    if (type == 0) {
      if (error) *error = "libavcodec is built without VA-API";
      return false;
    }
    const int made = av.av_hwdevice_ctx_create(&impl_->card, type, nullptr, nullptr, 0);
    if (made < 0) {
      if (error) *error = "VA-API: " + Reason(made);
      return false;
    }
  }
  impl_->codec = av.avcodec_alloc_context3(decoder);
  impl_->frame = av.av_frame_alloc();
  impl_->in_memory = av.av_frame_alloc();
  impl_->packet = av.av_packet_alloc();
  if (!impl_->codec || !impl_->frame || !impl_->in_memory || !impl_->packet) {
    if (error) *error = "the decoder: no memory";
    return false;
  }
  const int threads = worker_threads > 0 ? worker_threads : std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 4);
  for (const auto& [name, value] : {std::pair<const char*, std::string>{"flags", "+low_delay"},
                                    {"thread_type", "slice"},
                                    {"threads", std::to_string(threads)}}) {
    if (const int set = av.av_opt_set(impl_->codec, name, value.c_str(), 0); set < 0) {
      if (error) *error = std::string("the decoder's setting ") + name + ": " + Reason(set);
      return false;
    }
  }
  // With the card given, libavcodec picks its format by itself with the stream's first header, and goes on in software
  // when the card can't decode this stream after all: Decode sees it by the picture's format.
  if (impl_->card) {
    ffmpeg::Buffer* const card = av.av_buffer_ref(impl_->card);
    std::memcpy(reinterpret_cast<char*>(impl_->codec) + av.hw_device_ctx, &card, sizeof(card));
  }
  impl_->on_card = impl_->card != nullptr;
  const int opened = av.avcodec_open2(impl_->codec, decoder, nullptr);
  if (opened < 0) {
    if (error) *error = "the decoder: " + Reason(opened);
    return false;
  }
  impl_->width = width;
  impl_->height = height;
  name_ = std::string("FFmpeg ") + (hevc ? "HEVC" : "H.264") + (hardware ? " VA-API (hardware)" : " (software)");
  return true;
}

bool H264Decoder::Open(int width, int height, std::string* error, bool hevc, int worker_threads, bool hardware,
                       IMFDXGIDeviceManager* manager) {
  hardware_refused_.clear();
  if (hardware) {
    if (OpenOne(width, height, &hardware_refused_, hevc, worker_threads, true, manager)) return true;
  }
  return OpenOne(width, height, error, hevc, worker_threads, false, nullptr);
}

bool H264Decoder::Decode(const uint8_t* data, size_t size, int64_t time_100ns, std::vector<uint8_t>& nv12, bool& got_frame,
                         int64_t& out_time_100ns, std::string* error) {
  got_frame = false;
  out_time_100ns = -1;
  const ffmpeg::Library& av = Load();
  // Copied: libavcodec wants the packet's end padded and its own.
  av.av_packet_unref(impl_->packet);
  if (av.av_new_packet(impl_->packet, int(size)) < 0) {
    if (error) *error = "decoder input buffer";
    return false;
  }
  std::memcpy(impl_->packet->data, data, size);
  impl_->packet->pts = time_100ns;
  const bool was_on_card = impl_->on_card;
  const int sent = av.avcodec_send_packet(impl_->codec, impl_->packet);
  // A packet that makes no sense (the stream joined before its first key frame, a lost part) shows nothing; the
  // program asks for a key frame then.
  if (sent == -ENOMEM) {
    if (error) *error = "the decoder: " + Reason(sent);
    return false;
  }
  while (av.avcodec_receive_frame(impl_->codec, impl_->frame) >= 0) {
    const ffmpeg::Frame* picture = impl_->frame;
    impl_->on_card = picture->format == Known().vaapi;
    if (impl_->on_card) {
      av.av_frame_unref(impl_->in_memory);
      impl_->in_memory->format = Known().nv12;
      const int read = av.av_hwframe_transfer_data(impl_->in_memory, impl_->frame, 0);
      if (read < 0) {
        if (error) *error = "the card's picture: " + Reason(read);
        return false;
      }
      impl_->in_memory->width = impl_->frame->width;  // the surface can be larger than the picture
      impl_->in_memory->height = impl_->frame->height;
      picture = impl_->in_memory;
    }
    if (!CopyOut(picture, nv12)) {
      if (error) *error = "the decoder's picture has a format this can't show";
      return false;
    }
    impl_->width = picture->width & ~1;
    impl_->height = picture->height & ~1;
    out_time_100ns = impl_->frame->pts == ffmpeg::kNoTime ? -1 : impl_->frame->pts;
    got_frame = true;
  }
  if (was_on_card && !impl_->on_card) {
    hardware_refused_ = "VA-API doesn't take this stream";
    if (const size_t at = name_.find(" VA-API (hardware)"); at != std::string::npos) name_.replace(at, std::string::npos, " (software)");
  }
  return true;
}

bool H264Decoder::hardware() const { return impl_->on_card; }
ID3D11Texture2D* H264Decoder::texture(unsigned*) const { return nullptr; }
bool H264Decoder::ReadTexture(std::vector<uint8_t>&, int*, int*) { return false; }
int H264Decoder::buffer_width() const { return impl_->width; }
int H264Decoder::buffer_height() const { return impl_->height; }
int H264Decoder::picture_width() const { return impl_->width; }
int H264Decoder::picture_height() const { return impl_->height; }

}  // namespace coop::video
