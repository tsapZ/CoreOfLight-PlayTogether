// sound_test: the sound's way without speakers: a tone through Opus and back, a lost packet, and the queue the SDL
// speakers are fed from (src/audio/play_queue.h). Exit code 0 when all pass.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "audio/audio.h"
#include "audio/play_queue.h"

using namespace coop::audio;

namespace {
int failed = 0;
void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failed;
}

double Loudness(const std::vector<int16_t>& pcm) {
  double sum = 0;
  for (const int16_t sample : pcm) sum += double(sample) * sample;
  return pcm.empty() ? 0.0 : std::sqrt(sum / double(pcm.size()));
}
}  // namespace

int main() {
  OpusEncoder encoder;
  OpusDecoder decoder;
  std::string error;
  Check(encoder.Open(128000, &error) && decoder.Open(&error), "Opus opens");
  std::vector<int16_t> frame, heard;
  std::vector<uint8_t> packet;
  bool all = true;
  size_t bytes = 0;
  for (uint64_t i = 0; i < 100; ++i) {
    FillTone(i, frame);
    all = all && encoder.Encode(frame.data(), packet) && decoder.Decode(packet.data(), packet.size(), heard) &&
          heard.size() == size_t(kFrameSamples) * kChannels;
    bytes += packet.size();
  }
  Check(all, "a second of 10 ms frames there and back");
  Check(bytes > 4000 && bytes < 32000, "at about the bitrate asked for");
  FillTone(0, frame);
  Check(std::abs(Loudness(heard) / Loudness(frame) - 1.0) < 0.1, "as loud as it was");
  Check(decoder.Decode(nullptr, 0, heard) && !heard.empty(), "a lost packet is filled in");

  PlayQueue queue;
  std::vector<int16_t> out(6, 1);
  queue.Take(out.data(), out.size());
  Check(out == std::vector<int16_t>(6, 0), "silence while nothing waits");
  const std::vector<int16_t> two = {1, 2, 3, 4};
  queue.Push(two.data(), 2);
  queue.Take(out.data(), out.size());
  Check(out == std::vector<int16_t>({1, 2, 3, 4, 0, 0}), "what waits first, then silence");
  std::vector<int16_t> much(PlayQueue::kMost * 2);
  for (size_t i = 0; i < much.size(); ++i) much[i] = int16_t(i);
  queue.Push(much.data(), int(much.size() / kChannels));
  queue.Take(out.data(), 1);
  Check(out[0] == much[much.size() - PlayQueue::kMost], "more than 60 ms: the oldest go");
  std::printf("%d failed\n", failed);
  return failed ? 1 : 0;
}
