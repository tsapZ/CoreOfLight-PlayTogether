// keyboard_pad_test: the guest's keyboard as a controller (src/input/keyboard_pad.h); exit code 0 when all pass.
#include "input/keyboard_pad.h"

#include <cstdio>
#include <cstdlib>
#include <set>

using coop::input::PadState;

static int failed = 0;

static void Check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAILED: %s\n", what);
    ++failed;
  }
}

static PadState Held(std::set<int> keys) {
  return coop::input::KeyboardPad([&keys](int vk) { return keys.contains(vk); });
}

int main() {
  Check(Held({}) == PadState{}, "nothing held: a pad at rest");
  Check(Held({'W', 'D'}).lx == 32767 && Held({'W', 'D'}).ly == 32767, "W + D: the left stick up and right");
  Check(Held({'A', 'D'}).lx == 0, "A + D cancel each other");
  Check(Held({0x20}).buttons == 0x1000, "Space: A");
  Check(Held({0x26}).ry == 32767 && Held({0x26}).buttons == 0, "Up: the right stick");
  Check(Held({0x10, 0x26}).ry == 0 && Held({0x10, 0x26}).buttons == 0x0001, "Shift + Up: the D-pad");
  Check(Held({0x0D}).buttons == 0x0010, "Enter: Start");
  Check(Held({0x12, 0x0D}).buttons == 0, "Alt + Enter: the window's, not Start");
  Check(Held({0x12, 0x09}).buttons == 0, "Alt + Tab: Windows', not Back");
  Check(Held({'Q'}).left_trigger == 255 && Held({'E'}).right_trigger == 255, "Q and E: the triggers");
  PadState pad;
  pad.buttons = 0x2000;
  pad.lx = -20000;
  const PadState both = coop::input::Together(pad, Held({'D', 0x20}));
  Check(both.buttons == 0x3000 && both.lx == 32767, "controller and keyboard together");
  Check(coop::input::Together(pad, PadState{}) == pad, "the keyboard at rest changes nothing");
  if (failed == 0) std::printf("all ok\n");
  return failed == 0 ? 0 : 1;
}
