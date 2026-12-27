// encode_clip --width=W --height=H --out=<file.h264> [--fps=60] [--kbps=6000] [--profile=base|main|high]
//             [--vbv-frames=N] [--qvs=N] [--min-qp=N] [--hevc] [--software]  < NV12 frames
//
// The quality bench's way into our own encoder (2026-12-14): NV12 frames on stdin (ffmpeg -i ref.mkv -f rawvideo
// -pix_fmt nv12 -), each through H264Encoder exactly as coop_probe sets it up (low-latency mode, CBR, the tuning
// switches), the access units into an Annex B file that the bench scores with VMAF like ffmpeg's own encodes. ffmpeg's
// h264_mf takes no buffer size, so before this the bench could not give the encoder we ship the 3-frame buffer the
// other configs had (research note, Bench 2).
//
// The encoder has no drain: the last frame goes in four more times and only frames with a time inside the clip are
// written. One line on stdout:
//   ENCODED encoder=<name> refused=<settings> frames=<n> kbps=<real> keyframes=<n> frame_kb_median=<kB>
//           frame_kb_p95=<kB> frame_kb_max=<kB>
// The frame sizes are what a real line feels: at 6 Mbit/s a 60 kB frame takes 80 ms to arrive.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <fcntl.h>
#include <io.h>

#include <windows.h>
#include <timeapi.h>

#include "video/h264.h"

#pragma comment(lib, "winmm.lib")

namespace {

double Percentile(std::vector<double> v, int pct) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  const size_t i = std::min(v.size() - 1, v.size() * size_t(pct) / 100);
  return v[i];
}

bool ReadAll(uint8_t* data, size_t size) {
  size_t got = 0;
  while (got < size) {
    const size_t n = std::fread(data + got, 1, size - got, stdin);
    if (n == 0) return false;
    got += n;
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  coop::video::EncoderSettings settings;
  settings.fps = 60;
  settings.bitrate_kbps = 6000;
  std::string out_path;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    const char* v = nullptr;  // the value after "--name=" of the option is() just matched
    const auto is = [&](const char* name) {
      const size_t n = std::strlen(name);
      v = arg.compare(0, n, name) == 0 ? arg.c_str() + n : nullptr;
      return v != nullptr;
    };
    if (is("--width=")) {
      settings.width = std::atoi(v);
    } else if (is("--height=")) {
      settings.height = std::atoi(v);
    } else if (is("--out=")) {
      out_path = v;
    } else if (is("--fps=")) {
      settings.fps = std::clamp(std::atoi(v), 1, 240);
    } else if (is("--kbps=")) {
      settings.bitrate_kbps = std::clamp(std::atoi(v), 100, 100000);
    } else if (is("--profile=")) {
      const std::string p = v;
      settings.profile = p == "high" ? 100 : p == "main" ? 77 : 66;
    } else if (is("--vbv-frames=")) {
      settings.vbv_frames = std::clamp(std::atoi(v), 0, 120);
    } else if (is("--qvs=")) {
      settings.quality_vs_speed = std::clamp(std::atoi(v), -1, 100);
    } else if (is("--min-qp=")) {
      settings.min_qp = std::clamp(std::atoi(v), -1, 51);
    } else if (arg == "--hevc") {
      settings.hevc = true;
    } else if (arg == "--software") {
      settings.hardware = false;
    } else {
      std::fprintf(stderr, "unknown option %s\n", arg.c_str());
      return 64;
    }
  }
  if (settings.width <= 0 || settings.height <= 0 || ((settings.width | settings.height) & 1) != 0 || out_path.empty()) {
    std::fputs("usage: encode_clip --width=W --height=H --out=<file.h264> [options] < NV12 frames\n", stderr);
    return 64;
  }
  _setmode(_fileno(stdin), _O_BINARY);
  // As coop_probe since 2026-12-14 (PreciseTimers): the AMD encoder runs on the timer tick it gets.
  timeBeginPeriod(1);

  std::string error;
  if (!coop::video::StartMediaFoundation(&error)) {
    std::fprintf(stderr, "ERROR %s\n", error.c_str());
    return 3;
  }
  int rc = 0;
  {
    coop::video::H264Encoder encoder;
    if (!encoder.Open(settings, &error)) {
      std::fprintf(stderr, "ERROR %s\n", error.c_str());
      coop::video::StopMediaFoundation();
      return 3;
    }
    FILE* out = std::fopen(out_path.c_str(), "wb");
    if (!out) {
      std::fprintf(stderr, "ERROR cannot write %s\n", out_path.c_str());
      coop::video::StopMediaFoundation();
      return 3;
    }
    const size_t frame_bytes = size_t(settings.width) * size_t(settings.height) * 3 / 2;
    std::vector<uint8_t> frame(frame_bytes);
    std::vector<coop::video::EncodedFrame> encoded;
    std::vector<double> sizes_kb;
    uint64_t bytes = 0;
    int keyframes = 0;
    int64_t frames = 0;
    const auto frame_time = [&](int64_t n) { return n * 10'000'000 / settings.fps; };
    // The clip's frames are 0..frames-1 (known once stdin ends); a frame out of the encoder belongs to the frame its
    // time names. Keep() writes those inside the clip, in the order they come (the encoder keeps the order).
    const auto keep = [&](int64_t clip_frames) {
      for (const auto& f : encoded) {
        const int64_t n = (f.time_100ns * settings.fps + 5'000'000) / 10'000'000;
        if (clip_frames >= 0 && n >= clip_frames) continue;
        std::fwrite(f.data.data(), 1, f.data.size(), out);
        bytes += f.data.size();
        sizes_kb.push_back(f.data.size() / 1000.0);
        keyframes += f.key_frame ? 1 : 0;
      }
    };
    while (ReadAll(frame.data(), frame_bytes)) {
      if (!encoder.Encode(frame.data(), frame_time(frames), encoded, &error)) {
        std::fprintf(stderr, "ERROR frame %lld: %s\n", static_cast<long long>(frames), error.c_str());
        rc = 4;
        break;
      }
      keep(-1);
      ++frames;
    }
    // No drain call: the last frame again (times after the clip) pushes out what the encoder still holds.
    for (int extra = 0; rc == 0 && frames > 0 && extra < 4; ++extra) {
      if (!encoder.Encode(frame.data(), frame_time(frames + extra), encoded, &error)) break;
      keep(frames);
    }
    std::fclose(out);
    const double seconds = frames > 0 ? double(frames) / settings.fps : 1.0;
    std::printf("ENCODED encoder=%s refused=%s frames=%zu kbps=%.0f keyframes=%d frame_kb_median=%.1f "
                "frame_kb_p95=%.1f frame_kb_max=%.1f\n",
                encoder.name().c_str(), encoder.refused().empty() ? "-" : encoder.refused().c_str(), sizes_kb.size(),
                bytes * 8 / 1000.0 / seconds, keyframes, Percentile(sizes_kb, 50), Percentile(sizes_kb, 95),
                sizes_kb.empty() ? 0.0 : *std::max_element(sizes_kb.begin(), sizes_kb.end()));
    if (sizes_kb.size() != size_t(frames)) {
      std::fprintf(stderr, "WARNING %zu of %lld frames came out\n", sizes_kb.size(), static_cast<long long>(frames));
    }
  }
  coop::video::StopMediaFoundation();
  return rc;
}
