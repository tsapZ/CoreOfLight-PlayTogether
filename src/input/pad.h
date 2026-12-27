// The guest's controller for the host's game: the guest reads its pad
// (XInput) and sends the whole state on the unreliable "input" channel, on every change and at least every
// 50 ms, so a lost message is made up by the next one. The host keeps the newest state; what feeds it to the
// game (a skylanders-portal network pad) is still open.
#pragma once

#include <cstdint>

namespace coop::input {

// XINPUT_GAMEPAD's fields, in the same order.
struct PadState {
  uint16_t buttons = 0;
  uint8_t left_trigger = 0;
  uint8_t right_trigger = 0;
  int16_t lx = 0;
  int16_t ly = 0;
  int16_t rx = 0;
  int16_t ry = 0;
  bool operator==(const PadState&) const = default;
};

// The pad of XInput user 0-3; false when none is connected there.
bool ReadPad(int user, PadState& out);

// The guest's --pad without a number: the controller in use, of any kind (input/pad_reader.h).
constexpr int kAutoPad = 4;

// A pad that moves by itself, for tests without a controller: the left stick on a circle once a second,
// A pressed for 250 ms every 500 ms.
PadState TestPattern(int64_t time_us);

// Waits about `ms` milliseconds with a high-resolution timer: a plain sleep is as coarse as Windows' 15.6 ms
// timer (the first test sent 410 pad messages in 6 s instead of about 1500 at a 4 ms poll).
void PollWait(int ms);

}  // namespace coop::input
