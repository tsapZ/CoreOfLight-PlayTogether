// The system's own FFmpeg libraries (libavcodec, libavutil), opened while the program runs: nothing of FFmpeg is linked,
// built or shipped here, and a system without them still starts the program. Only the few functions the decoder needs,
// declared here instead of taken from FFmpeg's headers, because one program has to work with every version around:
//
//   libavcodec 58, libavutil 56   FFmpeg 4.4   Ubuntu 22.04
//   libavcodec 59, libavutil 57   FFmpeg 5.x   Debian 12
//   libavcodec 60, libavutil 58   FFmpeg 6.x   Ubuntu 24.04
//   libavcodec 61, libavutil 59   FFmpeg 7.x   Debian 13
//   libavcodec 62, libavutil 60   FFmpeg 8.x   Arch
//
// Settings go through av_opt_set and formats through their names. The fields used directly lie at the same place in all
// five (tools/ffmpeg_layout.sh prints them from each version's headers); only AVCodecContext::hw_device_ctx moved, so its
// place is in the table. FFmpeg only adds fields at the end within one major version. A version not in the table isn't
// tried: its structs may have moved.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace coop::ffmpeg {

// The start of AVFrame.
struct Frame {
  uint8_t* data[8];
  int linesize[8];
  uint8_t** extended_data;
  int width, height;
  int nb_samples;
  int format;
  int type_and_aspect[4];
  int64_t pts;
};
static_assert(offsetof(Frame, linesize) == 64 && offsetof(Frame, width) == 104 && offsetof(Frame, height) == 108 &&
              offsetof(Frame, format) == 116 && offsetof(Frame, pts) == 136);

// The start of AVPacket.
struct Packet {
  void* buf;
  int64_t pts;
  int64_t dts;
  uint8_t* data;
  int size;
};
static_assert(offsetof(Packet, pts) == 8 && offsetof(Packet, data) == 24 && offsetof(Packet, size) == 32);

struct Codec;    // AVCodec
struct Context;  // AVCodecContext
struct Buffer;   // AVBufferRef

inline constexpr int64_t kNoTime = INT64_MIN;  // AV_NOPTS_VALUE

struct Library {
  int version = 0;                   // libavcodec's major version, 0: none that fits
  std::string why;                   // then: what was missing, in English
  std::ptrdiff_t hw_device_ctx = 0;  // the place of AVCodecContext::hw_device_ctx

  // libavcodec
  unsigned (*avcodec_version)();
  const Codec* (*avcodec_find_decoder_by_name)(const char* name);
  Context* (*avcodec_alloc_context3)(const Codec*);
  void (*avcodec_free_context)(Context**);
  int (*avcodec_open2)(Context*, const Codec*, void** options);
  int (*avcodec_send_packet)(Context*, const Packet*);
  int (*avcodec_receive_frame)(Context*, Frame*);
  Packet* (*av_packet_alloc)();
  void (*av_packet_free)(Packet**);
  void (*av_packet_unref)(Packet*);
  int (*av_new_packet)(Packet*, int size);
  // libavutil
  Frame* (*av_frame_alloc)();
  void (*av_frame_free)(Frame**);
  void (*av_frame_unref)(Frame*);
  Buffer* (*av_buffer_ref)(const Buffer*);
  void (*av_buffer_unref)(Buffer**);
  int (*av_opt_set)(void* object, const char* name, const char* value, int search_flags);
  int (*av_get_pix_fmt)(const char* name);
  int (*av_hwdevice_iterate_types)(int previous);
  const char* (*av_hwdevice_get_type_name)(int type);
  int (*av_hwdevice_ctx_create)(Buffer**, int type, const char* device, void* options, int flags);
  int (*av_hwframe_transfer_data)(Frame* to, const Frame* from, int flags);
  int (*av_strerror)(int code, char* text, size_t size);
  void (*av_log_set_level)(int level);
};

// Opened with the first call and kept for the program's life. Any thread.
const Library& Load();

}  // namespace coop::ffmpeg
