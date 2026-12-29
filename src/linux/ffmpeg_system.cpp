#include "linux/ffmpeg_system.h"

#include <dlfcn.h>

namespace coop::ffmpeg {
namespace {

struct Version {
  int avcodec, avutil;
  std::ptrdiff_t hw_device_ctx;
};
// The newest first. The places come from tools/ffmpeg_layout.sh; 64-bit x86 and ARM lay them out alike.
constexpr Version kVersions[] = {{62, 60, 560}, {61, 59, 560}, {60, 58, 864}, {59, 57, 872}, {58, 56, 1032}};
static_assert(sizeof(void*) == 8);

template <typename Function>
void Find(void* library, const char* name, Function& function, std::string& missing) {
  function = reinterpret_cast<Function>(dlsym(library, name));
  if (!function && missing.empty()) missing = name;
}

// False when this version isn't there, or with `why` when it is but can't be used.
bool TryOne(const Version& version, Library& lib, std::string& why) {
  const std::string util_name = "libavutil.so." + std::to_string(version.avutil);
  const std::string codec_name = "libavcodec.so." + std::to_string(version.avcodec);
  // RTLD_LOCAL: what these bring along (Opus, TLS libraries) stays apart from our own copies. Neither is ever closed.
  void* const codec = dlopen(codec_name.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!codec) return false;
  void* const util = dlopen(util_name.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!util) {
    why = codec_name + " without " + util_name;
    return false;
  }
  std::string missing;
#define COOP_FIND(library, name) Find(library, #name, lib.name, missing)
  COOP_FIND(codec, avcodec_version);
  COOP_FIND(codec, avcodec_find_decoder_by_name);
  COOP_FIND(codec, avcodec_alloc_context3);
  COOP_FIND(codec, avcodec_free_context);
  COOP_FIND(codec, avcodec_open2);
  COOP_FIND(codec, avcodec_send_packet);
  COOP_FIND(codec, avcodec_receive_frame);
  COOP_FIND(codec, av_packet_alloc);
  COOP_FIND(codec, av_packet_free);
  COOP_FIND(codec, av_packet_unref);
  COOP_FIND(codec, av_new_packet);
  COOP_FIND(util, av_frame_alloc);
  COOP_FIND(util, av_frame_free);
  COOP_FIND(util, av_frame_unref);
  COOP_FIND(util, av_buffer_ref);
  COOP_FIND(util, av_buffer_unref);
  COOP_FIND(util, av_opt_set);
  COOP_FIND(util, av_get_pix_fmt);
  COOP_FIND(util, av_hwdevice_iterate_types);
  COOP_FIND(util, av_hwdevice_get_type_name);
  COOP_FIND(util, av_hwdevice_ctx_create);
  COOP_FIND(util, av_hwframe_transfer_data);
  COOP_FIND(util, av_strerror);
  COOP_FIND(util, av_log_set_level);
#undef COOP_FIND
  if (missing.empty() && int(lib.avcodec_version() >> 16) != version.avcodec) missing = "its own version number";
  if (!missing.empty()) {
    why = codec_name + " lacks " + missing;
    return false;
  }
  lib.version = version.avcodec;
  lib.hw_device_ctx = version.hw_device_ctx;
  return true;
}

}  // namespace

const Library& Load() {
  static const Library loaded = [] {
    Library lib{};
    std::string why = "no libavcodec.so.58 to 62 here";
    for (const Version& version : kVersions) {
      if (TryOne(version, lib, why)) {
        lib.av_log_set_level(-8);  // AV_LOG_QUIET: a lost packet is said by the program itself
        return lib;
      }
    }
    lib.why = why;
    return lib;
  }();
  return loaded;
}

}  // namespace coop::ffmpeg
