// decode_lag <file.h264> [--no-aud] [--no-dup-header]: feeds an Annex B file (coop_probe --dump: three frames) to the
// guest's decoder one access unit at a time (split before each AUD) and prints after which input each picture comes
// out. 2026-11-28: AMD's hardware encoder's stream came out of Microsoft's decoder a frame late (27 ms against 7 ms);
// this shows the lag without a graphics card turn, and which change to the stream removes it.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "video/h264.h"

namespace {

std::vector<std::vector<uint8_t>> SplitAtAud(const std::vector<uint8_t>& data) {
  std::vector<size_t> starts;
  for (size_t i = 0; i + 4 < data.size(); ++i) {
    const bool sc4 = data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 0 && data[i + 3] == 1;
    if (sc4 && (data[i + 4] & 0x1F) == 9) starts.push_back(i);
  }
  std::vector<std::vector<uint8_t>> units;
  if (starts.empty() || starts[0] != 0) starts.insert(starts.begin(), 0);
  for (size_t k = 0; k < starts.size(); ++k) {
    const size_t end = k + 1 < starts.size() ? starts[k + 1] : data.size();
    units.emplace_back(data.begin() + starts[k], data.begin() + end);
  }
  return units;
}

// Drops NAL units of one type (start codes kept for the rest).
std::vector<uint8_t> Without(const std::vector<uint8_t>& au, int type) {
  std::vector<uint8_t> out;
  size_t i = 0;
  while (i < au.size()) {
    size_t next = i + 3;
    while (next + 3 < au.size() && !(au[next] == 0 && au[next + 1] == 0 && au[next + 2] == 1)) ++next;
    if (next + 3 >= au.size()) next = au.size();
    size_t start = i;
    while (start < next && au[start] == 0) ++start;
    const int t = start + 1 < next ? (au[start + 1] & 0x1F) : -1;
    // (A 4-byte start code's leading zero stays with the unit before: trailing zeros are allowed.)
    if (t != type) out.insert(out.end(), au.begin() + i, au.begin() + next);
    i = next;
  }
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fputs("usage: decode_lag <file.h264> [--no-aud]\n", stderr);
    return 64;
  }
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  bool no_aud = false, join_first = false, no_filler = false;
  for (int i = 2; i < argc; ++i) {
    no_aud |= std::strcmp(argv[i], "--no-aud") == 0;
    // --no-filler: without filler data NAL units (type 12): AMD's CBR pads frames with them, and the decoder
    // then held the frame until the next one came.
    no_filler |= std::strcmp(argv[i], "--no-filler") == 0;
    // --join-first: the first two units as one input, as the probe sends a key frame with the sequence header
    // put in front of the encoder's own AUD + SPS + PPS.
    join_first |= std::strcmp(argv[i], "--join-first") == 0;
  }
  FILE* f = std::fopen(argv[1], "rb");
  if (!f) return 1;
  std::vector<uint8_t> data;
  uint8_t buf[65536];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) data.insert(data.end(), buf, buf + n);
  std::fclose(f);

  std::string error;
  if (!coop::video::StartMediaFoundation(&error)) {
    std::printf("ERROR %s\n", error.c_str());
    return 1;
  }
  {
    coop::video::H264Decoder decoder;  // released before Media Foundation stops
    if (!decoder.Open(1920, 1080, &error)) {
      std::printf("ERROR %s\n", error.c_str());
      return 1;
    }
    auto units = SplitAtAud(data);
    if (join_first && units.size() > 1) {
      units[0].insert(units[0].end(), units[1].begin(), units[1].end());
      units.erase(units.begin() + 1);
    }
    int input = 0;
    for (const auto& unit : units) {
      auto au = no_aud ? Without(unit, 9) : unit;
      if (no_filler) au = Without(au, 12);
      std::vector<uint8_t> nv12;
      bool got = false;
      int64_t out_time = -1;
      if (!decoder.Decode(au.data(), au.size(), int64_t(input) * 166667, nv12, got, out_time, &error)) {
        std::printf("ERROR %s\n", error.c_str());
        return 1;
      }
      std::printf("input %d (%zu bytes): %s\n", input, au.size(),
                  got ? ("picture of input " + std::to_string((out_time + 83333) / 166667)).c_str() : "nothing");
      ++input;
    }
  }
  coop::video::StopMediaFoundation();
  return 0;
}
