// The picture stream's rate controller (the host side; research note "coop-streaming-quality", step 4).
//
// The guest's FrameShown messages give each frame's transit: when its first packet came on the guest minus when the
// host handed it to sendFrame (the queue ahead of it; the frame's own size would add its time on the line). Per
// 250 ms window the median transit minus the lowest window median of the last 10 s is the queue the line holds (any
// clock offset between the two PCs cancels; a free line reads 0-1 ms). The loss is the larger of the frames sent
// but never shown and the picture packets the guest asked for again (a line kept full holds its queue steady, so
// only the loss shows it; the frames mostly still arrive, resent and late). The rules follow Google's congestion
// control (draft-ietf-rmcat-gcc-02), simplified for one guest:
//   - loss over 10 %: rate x (1 - loss / 2);
//   - queue over 15 ms in a window, or over 4 ms in two windows in a row (one scene cut makes a single window of
//     about 10 ms): 0.85 x the rate that arrived, at least 15 % and at most 30 % down; 15 % when the stream used
//     under 70 % of its rate (light content: what arrived says nothing about the line);
//   - neither for a second: up, after GCC's near/far idea. The rate that arrived at the last cut is the line's
//     capacity: near it (over 80 %) 5 % a second, below that 8 %; with none known (none yet, or 20 % more
//     arrived than it: the line got faster) 15 %, up to the maximum.
// A line whose delay jumps about from frame to frame (Wi-Fi) has high medians too, and no lower rate helps there: both
// queue limits grow with that jitter (how far the steps between frames lie from their median, so a queue that grows
// steadily adds nothing to it), up to 60 ms.
// A decrease waits half a second after the last one (the queue needs that long to drain) unless the queue still
// grows. Not thread-safe: the caller holds one lock around Sent, Shown, Packets and Tick.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <vector>

namespace coop {

class RateController {
 public:
  struct Config {
    int max_kbps = 8000;
    int min_kbps = 1000;
    int64_t window_us = 250'000;
    int64_t base_span_us = 10'000'000;   // the base transit: the lowest window median this far back
    int64_t loss_lag_us = 300'000;       // a frame counts as lost when not shown this long after it went out
    int64_t loss_span_us = 1'000'000;    // the loss over the frames sent in this span (before the lag)
    double queue_high_ms = 15.0;
    double queue_low_ms = 4.0;
  };

  explicit RateController(const Config& config) : c_(config), target_(double(config.max_kbps)) {}

  // A frame went out (handed to sendFrame). A key frame's own queue drains by itself: the delay rule skips the
  // windows until it has been shown (loss still counts).
  void Sent(uint32_t frame, uint32_t bytes, int64_t now_us, bool key_frame) {
    if (key_frame) key_hold_until_us_ = now_us + 2 * c_.window_us;
    frames_.push_back({frame, now_us, bytes, false});
    while (!frames_.empty() && now_us - frames_.front().sent_us > c_.loss_lag_us + c_.loss_span_us + 1'000'000)
      frames_.pop_front();
  }

  // The guest showed a frame: transit_us is its arrival there minus Sent's time (with any constant clock offset).
  void Shown(uint32_t frame, int64_t transit_us, int64_t /*now_us*/) {
    for (auto it = frames_.rbegin(); it != frames_.rend(); ++it) {
      if (it->frame != frame) continue;
      if (it->shown) return;
      it->shown = true;
      window_transits_.push_back(transit_us);
      window_bytes_ += it->bytes;
      shown_bytes_ += it->bytes;
      return;
    }
  }

  // The picture packets sent the first time and those the guest asked for again (RTCP NACK), both counted from the
  // start. Over a line kept full the frames mostly still arrive (resent, late), so only the packets show the loss.
  void Packets(uint64_t sent_total, uint64_t nacked_total) {
    packets_sent_total_ = sent_total;
    packets_nacked_total_ = nacked_total;
  }

  // Once per frame loop turn; decides once a window. True when the target moved 2 % or more from the last one
  // reported (then the caller sets the encoder's rate to target_kbps()).
  bool Tick(int64_t now_us) {
    if (window_start_us_ == 0) window_start_us_ = now_us;
    if (now_us - window_start_us_ > 4 * c_.window_us) {
      // A gap with no ticks (the game's window still to come after the connection check): what came in it says
      // nothing about one window, and the climb would multiply by its whole length.
      StartWindow(now_us);
      return false;
    }
    const int64_t span = now_us - window_start_us_;
    if (span < c_.window_us) return false;

    const size_t n = window_transits_.size();
    recv_kbps_ = double(window_bytes_) * 8000.0 / double(span);
    double trend_ms = 0.0;
    bool have_queue = false;
    if (n >= 3) {
      std::vector<int64_t> v = window_transits_;
      std::nth_element(v.begin(), v.begin() + n / 2, v.end());
      const int64_t median = v[n / 2];
      medians_.push_back({now_us, median});
      while (now_us - medians_.front().at_us > c_.base_span_us) medians_.pop_front();
      int64_t base = median;
      for (const auto& m : medians_) base = std::min(base, m.transit_us);
      queue_ms_ = double(median - base) / 1000.0;
      std::vector<int64_t> steps;
      for (size_t i = 1; i < n; ++i) steps.push_back(window_transits_[i] - window_transits_[i - 1]);
      const auto middle = [](std::vector<int64_t>& s) {
        std::nth_element(s.begin(), s.begin() + s.size() / 2, s.end());
        return s[s.size() / 2];
      };
      const int64_t step = middle(steps);
      for (int64_t& s : steps) s = std::abs(s - step);
      const double jitter = double(middle(steps)) / 1000.0;
      jitter_ms_ += (jitter - jitter_ms_) * 0.2;  // about the last second
      if (have_last_median_) trend_ms = double(median - last_median_) / 1000.0;
      last_median_ = median;
      have_last_median_ = true;
      have_queue = true;
    }

    int counted = 0, lost = 0;  // a span with no frame shown at all says nothing (a guest that can't be read)
    for (const auto& f : frames_) {
      const int64_t age = now_us - f.sent_us;
      if (age < c_.loss_lag_us || age > c_.loss_lag_us + c_.loss_span_us || f.sent_us < loss_from_us_) continue;
      ++counted;
      lost += f.shown ? 0 : 1;
    }
    frame_loss_ = counted >= 10 && lost < counted ? double(lost) / counted : 0.0;
    // The first window after a fresh start doesn't count: its NACKs are mostly for packets sent before it.
    if (!skip_packet_window_)
      packet_windows_.push_back({packets_sent_total_ - packets_sent_seen_, packets_nacked_total_ - packets_nacked_seen_});
    skip_packet_window_ = false;
    packets_sent_seen_ = packets_sent_total_;
    packets_nacked_seen_ = packets_nacked_total_;
    const size_t keep = size_t(std::max<int64_t>(1, c_.loss_span_us / c_.window_us));
    while (packet_windows_.size() > keep) packet_windows_.pop_front();
    uint64_t sent = 0, nacked = 0;
    for (const auto& w : packet_windows_) {
      sent += w.sent;
      nacked += w.nacked;
    }
    packet_loss_ = sent >= 50 ? std::min(1.0, double(nacked) / double(sent)) : 0.0;
    loss_ = std::max(frame_loss_, packet_loss_);

    const bool may_decrease = now_us - last_decrease_us_ > 500'000 || trend_ms > 2.0;
    const double low_ms = std::min(60.0, std::max(c_.queue_low_ms, 3.0 * jitter_ms_));
    const double high_ms = std::min(60.0, std::max(c_.queue_high_ms, 5.0 * jitter_ms_));
    const bool over_low = have_queue && queue_ms_ > low_ms;
    const bool delay_over = have_queue && now_us >= key_hold_until_us_ &&
                            (queue_ms_ > high_ms || (over_low && last_over_low_));
    last_over_low_ = over_low;
    if (capacity_kbps_ > 0 && recv_kbps_ > 1.2 * capacity_kbps_)
      capacity_kbps_ = 0;  // the line may have changed: climb fast again
    const bool used_rate = recv_kbps_ >= 0.7 * target_;  // under that, what arrived says nothing about the line
    action_ = "hold";
    if (loss_ > 0.10 && may_decrease) {
      if (used_rate) capacity_kbps_ = recv_kbps_;
      target_ *= std::max(0.5, 1.0 - loss_ / 2);
      last_decrease_us_ = now_us;
      ForgetLoss(now_us);
      action_ = "loss";
    } else if (delay_over && may_decrease) {
      if (used_rate) capacity_kbps_ = recv_kbps_;
      target_ = !used_rate ? 0.85 * target_ : std::min(0.85 * target_, std::max(0.85 * recv_kbps_, 0.7 * target_));
      last_decrease_us_ = now_us;
      ForgetLoss(now_us);
      action_ = "delay";
    } else if (have_queue && !over_low && loss_ < 0.02 && now_us - last_decrease_us_ > 1'000'000) {
      const double per_second = capacity_kbps_ <= 0 ? 0.15 : target_ > 0.8 * capacity_kbps_ ? 0.05 : 0.08;
      target_ *= 1.0 + per_second * double(span) / 1e6;
      action_ = capacity_kbps_ <= 0 ? "up" : target_ > 0.8 * capacity_kbps_ ? "up-near" : "up-below";
    }
    target_ = std::clamp(target_, double(c_.min_kbps), double(c_.max_kbps));

    window_transits_.clear();
    window_bytes_ = 0;
    window_start_us_ = now_us;
    if (reported_ <= 0 || std::abs(target_ - reported_) >= 0.02 * reported_ ||
        (target_ == c_.max_kbps && reported_ != c_.max_kbps)) {
      reported_ = target_;
      return true;
    }
    return false;
  }

  int target_kbps() const { return int(target_ + 0.5); }
  // More than the start allowed (two PCs on one local network): the climb goes on up to it, 15 % a second.
  void RaiseMax(int kbps) { c_.max_kbps = std::max(c_.max_kbps, kbps); }
  // The bytes of all frames shown so far (what arrived over a span: the difference of two reads).
  uint64_t shown_bytes() const { return shown_bytes_; }
  // A new start (the game's picture after the connection check): this rate, also the capacity the climb is near,
  // with the loss so far forgotten; reported at the next window.
  void StartAt(double kbps, int64_t now_us) {
    target_ = std::clamp(kbps, double(c_.min_kbps), double(c_.max_kbps));
    capacity_kbps_ = target_ / 0.85;
    last_decrease_us_ = now_us;
    ForgetLoss(now_us);
    StartWindow(0);  // the next tick starts a fresh window
    reported_ = 0.0;
  }
  // The last window, for the RATE line.
  double queue_ms() const { return queue_ms_; }
  double jitter_ms() const { return jitter_ms_; }
  double loss() const { return loss_; }
  double frame_loss() const { return frame_loss_; }
  double packet_loss() const { return packet_loss_; }
  double recv_kbps() const { return recv_kbps_; }
  const char* action() const { return action_; }

 private:
  // After a cut the loss counts afresh: its span is a second and cuts may come half a second apart, so the next
  // cut would count the same losses again.
  void StartWindow(int64_t now_us) {
    window_start_us_ = now_us;
    window_transits_.clear();
    window_bytes_ = 0;
  }

  void ForgetLoss(int64_t now_us) {
    loss_from_us_ = now_us;
    packet_windows_.clear();
    skip_packet_window_ = true;
  }

  struct FrameRecord {
    uint32_t frame;
    int64_t sent_us;
    uint32_t bytes;
    bool shown;
  };
  struct Median {
    int64_t at_us;
    int64_t transit_us;
  };

  Config c_;
  double target_;
  double reported_ = 0.0;
  std::deque<FrameRecord> frames_;
  std::vector<int64_t> window_transits_;
  uint64_t window_bytes_ = 0;
  uint64_t shown_bytes_ = 0;
  int64_t loss_from_us_ = 0;  // frames sent before this don't count for the loss (the last cut counted them)
  bool skip_packet_window_ = false;
  int64_t window_start_us_ = 0;
  std::deque<Median> medians_;
  int64_t last_median_ = 0;
  bool have_last_median_ = false;
  double jitter_ms_ = 0.0;
  int64_t last_decrease_us_ = -10'000'000;
  int64_t key_hold_until_us_ = 0;
  bool last_over_low_ = false;
  double capacity_kbps_ = 0.0;  // what arrived at the last cut (0: none known)
  struct PacketWindow {
    uint64_t sent;
    uint64_t nacked;
  };
  std::deque<PacketWindow> packet_windows_;
  uint64_t packets_sent_total_ = 0, packets_nacked_total_ = 0, packets_sent_seen_ = 0, packets_nacked_seen_ = 0;
  double queue_ms_ = 0.0, loss_ = 0.0, frame_loss_ = 0.0, packet_loss_ = 0.0, recv_kbps_ = 0.0;
  const char* action_ = "hold";
};

}  // namespace coop
