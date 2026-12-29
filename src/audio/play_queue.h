// The sound that waits for the speakers: kept short, silence when nothing waits. The same rules as in audio_win.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>

#include "audio/audio.h"

namespace coop::audio {

class PlayQueue {
 public:
  static constexpr size_t kMost = size_t(kRate / 1000 * 60) * kChannels;  // 60 ms

  void Push(const int16_t* samples, int frames) {
    std::lock_guard lock(mutex_);
    queue_.insert(queue_.end(), samples, samples + size_t(frames) * kChannels);
  }

  // The next `count` samples (interleaved). More than 60 ms waiting means the network caught up: the oldest go.
  void Take(int16_t* out, size_t count) {
    std::lock_guard lock(mutex_);
    while (queue_.size() > kMost) queue_.pop_front();
    for (size_t i = 0; i < count; ++i) {
      if (queue_.empty()) {
        out[i] = 0;
      } else {
        out[i] = queue_.front();
        queue_.pop_front();
      }
    }
  }

 private:
  std::mutex mutex_;
  std::deque<int16_t> queue_;
};

}  // namespace coop::audio
