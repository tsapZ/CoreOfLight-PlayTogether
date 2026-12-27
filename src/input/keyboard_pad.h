// The guest's keyboard as a controller (Core of Light #281): the games' own keys (the SDK's keybind_* defaults), so a
// friend finds them where they are in the game itself. The host's settings can't be read here, a guest has no copy of
// the game. On its own beside the guest's controller: both are put together, whichever is used.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>

#include "input/pad.h"

namespace coop::input {

// `down(vk)`: whether that key is held (Windows' virtual key codes).
template <typename Down>
PadState KeyboardPad(Down&& down) {
  // XINPUT_GAMEPAD's button bits.
  constexpr uint16_t kUp = 0x0001, kDown = 0x0002, kLeft = 0x0004, kRight = 0x0008, kStart = 0x0010, kBack = 0x0020,
                     kL3 = 0x0040, kR3 = 0x0080, kLb = 0x0100, kRb = 0x0200, kA = 0x1000, kB = 0x2000, kX = 0x4000,
                     kY = 0x8000;
  PadState pad;
  const auto set = [&pad](bool held, uint16_t button) {
    if (held) pad.buttons |= button;
  };
  const bool alt = down(0x12), shift = down(0x10);
  set(down(0xBA) || down(0x20), kA);           // ; Space
  set(down(0xDE) || down(0x08), kB);           // ' Backspace
  set(down('L'), kX);
  set(down('P'), kY);
  set(down('1'), kLb);
  set(down('3'), kRb);
  set(down('F'), kL3);
  set(down('K'), kR3);
  set(down('Z') || (down(0x09) && !alt), kBack);   // Tab; not Alt+Tab
  set(down('X') || (down(0x0D) && !alt), kStart);  // Enter; Alt+Enter is the window's full screen
  pad.left_trigger = down('Q') || down('I') ? 255 : 0;
  pad.right_trigger = down('E') || down('O') ? 255 : 0;
  const auto axis = [&down](int plus, int minus) {
    return int16_t((down(plus) ? 32767 : 0) - (down(minus) ? 32767 : 0));
  };
  pad.lx = axis('D', 'A');
  pad.ly = axis('W', 'S');
  // The arrows: the right stick, with Shift the D-pad.
  if (shift) {
    set(down(0x26), kUp);
    set(down(0x28), kDown);
    set(down(0x25), kLeft);
    set(down(0x27), kRight);
  } else {
    pad.rx = axis(0x27, 0x25);
    pad.ry = axis(0x26, 0x28);
  }
  return pad;
}

// Both at once: every button of either, and of each stick and trigger the one that is further out.
inline PadState Together(const PadState& a, const PadState& b) {
  const auto further = [](int16_t x, int16_t y) { return std::abs(int(x)) >= std::abs(int(y)) ? x : y; };
  PadState out;
  out.buttons = uint16_t(a.buttons | b.buttons);
  out.left_trigger = std::max(a.left_trigger, b.left_trigger);
  out.right_trigger = std::max(a.right_trigger, b.right_trigger);
  out.lx = further(a.lx, b.lx);
  out.ly = further(a.ly, b.ly);
  out.rx = further(a.rx, b.rx);
  out.ry = further(a.ry, b.ry);
  return out;
}

}  // namespace coop::input
