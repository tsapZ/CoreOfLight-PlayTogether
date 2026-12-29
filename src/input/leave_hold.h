// Leaving the friend's game with the controller alone: Back + Start (View + Menu on a Steam Deck) held for two seconds.
// The same two buttons open the portal menu in the host's game, so what the host gets of them is decided here:
//
// - Both within 200 ms: neither goes out. Let go within 600 ms it was meant for the portal menu, and the host gets the
//   two as one short press. Held longer the host never hears of them, whether it ends in leaving or not.
// - One alone: it goes out after those 200 ms, or as one short press when it is let go before. With another button (the
//   game's Back + X, Back + RB ...) both go out at once.
// - The second one later than 200 ms: the first is in the host's game already, so this is no leaving, both go through.
//
// Everything else on the pad goes through untouched. Header only, for the test.
#pragma once

#include <cstdint>

#include "input/pad.h"

namespace coop::input {

class LeaveHold {
 public:
  static constexpr int64_t kTogether = 200'000, kTap = 600'000, kLeave = 2'000'000;  // microseconds
  static constexpr int64_t kPress = 80'000;  // a short press as the host gets it: several messages, a few of its frames
  static constexpr uint16_t kStart = 0x0010, kBack = 0x0020, kBoth = kStart | kBack;

  // What of `pad` goes to the host now. Asked every few milliseconds.
  PadState Step(int64_t now_us, const PadState& pad) {
    const uint16_t down = pad.buttons & kBoth, others = pad.buttons & uint16_t(~kBoth);
    PadState out = pad;
    out.buttons = others;
    switch (state_) {
      case State::kFree:
        if (down == 0) break;
        since_us_ = now_us;
        first_ = down;
        state_ = others ? State::kThrough : down == kBoth ? State::kHeld : State::kOne;
        break;
      case State::kOne:
        if (down == kBoth && !others) {
          state_ = State::kHeld;
          since_us_ = now_us;
        } else if (others && down) {
          state_ = State::kThrough;
        } else if (down != first_) {  // let go, or the other one instead of it
          Press(now_us, first_);
          first_ = down;
          since_us_ = now_us;
          if (down == 0) state_ = State::kFree;
        } else if (now_us - since_us_ >= kTogether) {
          state_ = State::kThrough;
        }
        break;
      case State::kHeld:
        if (down != kBoth) {
          if (now_us - since_us_ < kTap) Press(now_us, kBoth);
          state_ = down ? State::kOver : State::kFree;
        } else if (now_us - since_us_ >= kLeave) {
          leave_ = true;
        }
        break;
      case State::kThrough:
      case State::kOver:
        if (down == 0) state_ = State::kFree;
        break;
    }
    if (state_ == State::kThrough) out.buttons |= down;
    if (now_us < press_until_us_) out.buttons |= press_;
    return out;
  }

  // How far the hold is, 0 to 1; 0 while it can still be a short press.
  float Part(int64_t now_us) const {
    if (state_ != State::kHeld || now_us - since_us_ < kTap) return 0.0f;
    const float part = float(now_us - since_us_) / float(kLeave);
    return part < 1.0f ? part : 1.0f;
  }
  bool leave() const { return leave_; }

 private:
  enum class State { kFree, kOne, kHeld, kThrough, kOver };
  void Press(int64_t now_us, uint16_t buttons) {
    press_ = buttons;
    press_until_us_ = now_us + kPress;
  }

  State state_ = State::kFree;
  int64_t since_us_ = 0, press_until_us_ = 0;
  uint16_t first_ = 0, press_ = 0;
  bool leave_ = false;
};

}  // namespace coop::input
