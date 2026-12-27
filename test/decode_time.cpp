// decode_time <file.h264|file.hevc> [--hevc] [--hw] [--width=1920] [--height=1080] [--dump-frame=N --dump=<file>]:
// --hw decodes on the graphics card (H264Decoder hardware); --dump writes frame N's NV12 picture (compare the
// software and the card's picture). Feeds an Annex B stream (a quality bench
// stream, our encoder's output) to the guest's decoder one access unit at a time (split before each access unit
// delimiter) and prints the decode time per frame and how many frames came out how late (2026-12-14: whether a guest
// PC can show HEVC at 1080p60, plan step 5; the H.264 stream for comparison).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "video/h264.h"

namespace {

int NalType(uint8_t first, bool hevc) { return hevc ? (first >> 1) & 0x3F : first & 0x1F; }

std::vector<std::vector<uint8_t>> SplitAtAud(const std::vector<uint8_t>& data, bool hevc) {
  const int aud = hevc ? 35 : 9;
  std::vector<size_t> starts;
  for (size_t i = 0; i + 4 < data.size(); ++i) {
    const bool sc4 = data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 0 && data[i + 3] == 1;
    const bool sc3 = data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1 && (i == 0 || data[i - 1] != 0);
    if (sc4 && NalType(data[i + 4], hevc) == aud) starts.push_back(i);
    else if (sc3 && NalType(data[i + 3], hevc) == aud) starts.push_back(i);
  }
  std::vector<std::vector<uint8_t>> units;
  if (starts.empty() || starts[0] != 0) starts.insert(starts.begin(), 0);
  for (size_t k = 0; k < starts.size(); ++k) {
    const size_t end = k + 1 < starts.size() ? starts[k + 1] : data.size();
    units.emplace_back(data.begin() + starts[k], data.begin() + end);
  }
  return units;
}

double Percentile(std::vector<double> v, double p) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  return v[std::min(v.size() - 1, size_t(p / 100.0 * double(v.size())))];
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fputs("decode_time <file> [--hevc] [--width=W] [--height=H]\n", stderr);
    return 64;
  }
  bool hevc = std::strstr(argv[1], ".hevc") != nullptr;
  int width = 1920, height = 1080, threads = 0;
  bool aud_after = false;  // a delimiter after each access unit too (tells a decoder that waits for the next one)
  bool hw = false;
  int dump_frame = -1;
  std::string dump;
  for (int i = 2; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--hevc") hevc = true;
    else if (a == "--aud-after") aud_after = true;
    else if (a == "--hw") hw = true;
    else if (a.rfind("--dump-frame=", 0) == 0) dump_frame = std::atoi(a.c_str() + 13);
    else if (a.rfind("--dump=", 0) == 0) dump = a.substr(7);
    else if (a.rfind("--threads=", 0) == 0) threads = std::atoi(a.c_str() + 10);
    else if (a.rfind("--width=", 0) == 0) width = std::atoi(a.c_str() + 8);
    else if (a.rfind("--height=", 0) == 0) height = std::atoi(a.c_str() + 9);
  }
  FILE* f = std::fopen(argv[1], "rb");
  if (!f) {
    std::fprintf(stderr, "cannot open %s\n", argv[1]);
    return 1;
  }
  std::vector<uint8_t> data;
  uint8_t chunk[65536];
  for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) > 0;) data.insert(data.end(), chunk, chunk + n);
  std::fclose(f);

  std::string error;
  if (!coop::video::StartMediaFoundation(&error)) {
    std::printf("ERROR %s\n", error.c_str());
    return 1;
  }
  int rc = 0;
  {
    coop::video::H264Decoder decoder;
    if (!decoder.Open(width, height, &error, hevc, threads, hw)) {
      std::printf("DECODER none: %s\n", error.c_str());
      rc = 2;
    } else {
      auto units = SplitAtAud(data, hevc);
      if (aud_after) {
        // H.264 only (type 9, primary_pic_type 7, its stop bit): the HEVC decoder gets one from H264Decoder itself.
        static const uint8_t kAud264[] = {0, 0, 0, 1, 0x09, 0xF0};
        for (auto& u : units) {
          if (!hevc) u.insert(u.end(), std::begin(kAud264), std::end(kAud264));
        }
      }
      std::vector<double> times;
      int out = 0, late = 0;
      std::vector<uint8_t> nv12;
      for (size_t i = 0; i < units.size(); ++i) {
        bool got = false;
        int64_t out_time = -1;
        const auto t0 = std::chrono::steady_clock::now();
        if (!decoder.Decode(units[i].data(), units[i].size(), int64_t(i) * 166'667, nv12, got, out_time, &error)) {
          std::printf("ERROR at unit %zu: %s\n", i, error.c_str());
          rc = 1;
          break;
        }
        times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        if (got) {
          if (out == dump_frame && !dump.empty()) {
            if (FILE* d = std::fopen(dump.c_str(), "wb")) {
              std::fwrite(nv12.data(), 1, nv12.size(), d);
              std::fclose(d);
            }
            std::printf("DUMP frame=%d bytes=%zu layout=%dx%d\n", out, nv12.size(), decoder.buffer_width(),
                        decoder.buffer_height());
          }
          ++out;
          if (out_time >= 0 && out_time < int64_t(i) * 166'667) ++late;
        }
      }
      std::printf("DECODER %s (%s): units=%zu frames_out=%d late=%d decode_median=%.2f p95=%.2f max=%.2f ms\n",
                  decoder.name().c_str(), hevc ? "HEVC" : "H.264", units.size(), out, late, Percentile(times, 50),
                  Percentile(times, 95), Percentile(times, 100));
      if (hw && !decoder.hardware()) std::printf("HARDWARE refused: %s\n", decoder.hardware_refused().c_str());
    }
  }
  coop::video::StopMediaFoundation();
  return rc;
}
