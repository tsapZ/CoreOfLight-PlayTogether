// The game's sound for the guest: captured from the game process alone (WASAPI process loopback, no
// change to the game, no other program's sound), encoded as Opus in 10 ms frames, played on the
// guest through WASAPI. 48 kHz stereo 16-bit throughout.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace coop::audio {

constexpr int kRate = 48000;
constexpr int kChannels = 2;
constexpr int kFrameSamples = 480;  // 10 ms per channel

// The process id of the first running process with this exe file name (case-insensitive), 0 if none.
uint32_t FindProcess(const std::string& exe_name);

// The sound of one process and its children, as it plays (silence when it plays nothing).
class ProcessLoopback {
 public:
  using Callback = std::function<void(const int16_t* samples, int frames)>;  // interleaved stereo
  ProcessLoopback();
  ~ProcessLoopback();
  bool Start(uint32_t pid, Callback callback, std::string* error);
  void Stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class OpusEncoder {
 public:
  ~OpusEncoder();
  bool Open(int bitrate, std::string* error);
  // One 10 ms frame (kFrameSamples x kChannels samples) in, one Opus packet out.
  bool Encode(const int16_t* frame, std::vector<uint8_t>& packet);

 private:
  void* enc_ = nullptr;
};

class OpusDecoder {
 public:
  ~OpusDecoder();
  bool Open(std::string* error);
  // One packet in, its samples out (interleaved stereo); an empty packet conceals a lost one.
  bool Decode(const uint8_t* packet, size_t size, std::vector<int16_t>& pcm);

 private:
  void* dec_ = nullptr;
};

// The guest's speakers: the default output device in shared mode, fed from a small buffer.
class Player {
 public:
  Player();
  ~Player();
  bool Start(std::string* error);
  void Push(const int16_t* samples, int frames);
  void Stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// A 440 Hz tone for tests without a game: the next 10 ms frame.
void FillTone(uint64_t frame_index, std::vector<int16_t>& frame);

}  // namespace coop::audio
