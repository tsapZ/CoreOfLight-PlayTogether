// The guest's controller: the one in use, of all that are connected, Xbox (XInput) or not (pad_sdl.h). It changes to
// another one when that one presses a button or moves a stick while the one in use doesn't, and to any connected one when
// it is gone. Before (first real test, 2026-12-21) it was XInput user 0 only.
#pragma once

#include <cstdint>
#include <string>

#include "input/pad.h"
#include "input/pad_sdl.h"

namespace coop::input {

// Pressing something, or a stick well off its centre (a resting stick drifts a little).
bool InUse(const PadState& pad);

class PadReader {
 public:
  // The pad in use now; false when none is connected. One thread, the one that made this object.
  bool Read(int64_t now_us, PadState& out);
  // What kind it is, for the log: "Xbox", "PlayStation", "Nintendo", "other" or "none".
  const char* Kind() const { return kind_; }

 private:
  SdlPads sdl_;
  bool xinput_there_[4] = {};
  int64_t xinput_asked_us_[4] = {};  // an empty slot is slow to ask: once a second
  uint64_t used_ = 0;                // 0: none; 1-4: XInput user + 1; else SDL's id + kSdl
  const char* kind_ = "none";
};

}  // namespace coop::input
