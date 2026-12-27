// The guest's controllers that XInput doesn't see: PlayStation, Switch and plain DirectInput pads, read through SDL's
// joystick part, the way the games read them on the host's side. Before, such a pad worked in Core of Light and did
// nothing in the friend's game (two reports on the first evening, 2026-12-21).
#pragma once

#include <cstdint>
#include <vector>

#include "input/pad.h"

namespace coop::input {

class SdlPads {
 public:
  SdlPads();   // starts SDL's joystick part; all calls on this one thread
  ~SdlPads();
  SdlPads(const SdlPads&) = delete;
  SdlPads& operator=(const SdlPads&) = delete;

  struct Pad {
    uint32_t id = 0;   // SDL's, never used again for another pad while the program runs
    uint16_t vendor = 0, product = 0;
    PadState state;
  };
  // Every connected pad that isn't an XInput one, with its state now.
  const std::vector<Pad>& Read();

 private:
  struct Open;
  std::vector<Open> open_;
  std::vector<Pad> pads_;
  bool ready_ = false;
};

}  // namespace coop::input
