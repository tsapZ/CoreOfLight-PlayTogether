// Both sides of a session in one problem report: each add-on sends the other one the lines of its output that a report
// may hold (session_line.h: numbers and known words, never a name, an address, a code or a path), and the other one
// prints them as "OTHER <line>". The receiver filters them again: what the other side sends is not to be trusted.
// On the control channel as kReport ('R') and the line; an older add-on ignores a kind it doesn't know.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>

#include "session_line.h"

namespace coop {

constexpr uint8_t kReport = 'R';

class PeerReport {
 public:
  static constexpr size_t kLongest = 1000;  // characters of a line
  static constexpr int kMostLines = 600;    // a session, each way
  static constexpr int kMostCuts = 40;      // of them "RATE cut" lines: a bad line cuts over and over

  // A line of our own output, from any thread; kept until Flush. Takes only its own lock, so a caller may hold others.
  void Add(std::string_view line) {
    const std::string kept = SessionLine(line);
    if (kept.empty() || kept.size() > kLongest) return;
    std::lock_guard lock(mutex_);
    if (lines_ >= kMostLines || (kept.starts_with("RATE ") && ++cuts_ > kMostCuts)) return;
    ++lines_;
    waiting_.push_back(kept);
  }

  // Sends what waits, oldest first; `send` returns false while the channel isn't open, the line then stays.
  void Flush(const std::function<bool(const std::string&)>& send) {
    for (;;) {
      std::string line;
      {
        std::lock_guard lock(mutex_);
        if (waiting_.empty()) return;
        line = waiting_.front();
      }
      if (!send(line)) return;
      std::lock_guard lock(mutex_);
      waiting_.pop_front();  // only one thread flushes, and Add only appends
    }
  }

  // A line from the other side: what may be printed of it, empty for nothing (the network's one thread).
  std::string Received(std::string_view line) {
    if (line.size() > kLongest || received_ >= kMostLines) return {};
    ++received_;
    const std::string kept = SessionLine(line);
    return kept.empty() ? kept : "OTHER " + kept;
  }

 private:
  std::mutex mutex_;
  std::deque<std::string> waiting_;
  int lines_ = 0, cuts_ = 0;
  int received_ = 0;
};

}  // namespace coop
