// So many packets a second, evenly: for the guesses (net/connect_help.cpp) and the side doors (net/side_doors.cpp). What
// was missed is not made up for: after a minute asleep (a closed laptop) there are `most` at once and then the usual pace.
#pragma once

#include <chrono>

namespace coop::net {

class Pace {
 public:
  using Clock = std::chrono::steady_clock;
  Pace(int per_second, int most) : step_(std::chrono::nanoseconds(1'000'000'000 / per_second)), most_(most) {}

  // How many are due now.
  int Due(Clock::time_point now) {
    if (next_ == Clock::time_point{}) next_ = now;
    if (now - next_ > step_ * (most_ - 1)) next_ = now - step_ * (most_ - 1);
    int due = 0;
    for (; next_ <= now; next_ += step_) ++due;
    return due;
  }

 private:
  Clock::duration step_;
  int most_;
  Clock::time_point next_{};
};

}  // namespace coop::net
