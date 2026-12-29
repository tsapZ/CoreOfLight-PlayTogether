// leave_hold_test: Back + Start held leaves the friend's game and never reaches it, a short press still opens the portal menu
// there (src/input/leave_hold.h). Each case is a list of presses; the pad is asked every 4 ms, as the program does, and
// what the host would get is written down. Exit code 0 when all pass.
#include "input/leave_hold.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

using coop::input::LeaveHold;
using coop::input::PadState;

struct At {
  int ms;
  uint16_t buttons;
};

struct Got {
  std::string text;  // "<ms>:<buttons> ..." every change the host gets
  int leave_ms = -1;
  bool both = false;     // Back and Start at the host at the same moment
  int bar_ms = -1;       // when the bar on the screen begins
};

Got Play(const std::vector<At>& presses, int until_ms) {
  LeaveHold hold;
  Got got;
  uint16_t last = 0;
  for (int ms = 0; ms <= until_ms; ms += 4) {
    PadState pad;
    pad.lx = 1234;
    for (const At& at : presses) {
      if (at.ms <= ms) pad.buttons = at.buttons;
    }
    const PadState out = hold.Step(int64_t(ms) * 1000 + 5'000'000, pad);
    if (out.lx != 1234) got.text += "stick! ";
    if (out.buttons != last) {
      char text[32];
      std::snprintf(text, sizeof text, "%d:%x ", ms, unsigned(out.buttons));
      got.text += text;
      last = out.buttons;
    }
    got.both |= (out.buttons & 0x30) == 0x30;
    if (hold.leave() && got.leave_ms < 0) got.leave_ms = ms;
    if (hold.Part(int64_t(ms) * 1000 + 5'000'000) > 0 && got.bar_ms < 0) got.bar_ms = ms;
  }
  return got;
}

int failed = 0;
void Is(const char* what, const Got& got, const std::string& text, int leave_ms) {
  const bool ok = got.text == text && got.leave_ms == leave_ms;
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) {
    ++failed;
    std::printf("     the host got \"%s\", left at %d ms\n     wanted       \"%s\", %d ms\n", got.text.c_str(), got.leave_ms, text.c_str(),
                leave_ms);
  }
}
void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failed;
}

}  // namespace

int main() {
  constexpr uint16_t kStart = 0x10, kBack = 0x20, kBoth = 0x30, kX = 0x4000, kA = 0x1000;
  // Leaving: nothing of it at the host.
  const Got held = Play({{100, kBoth}, {3000, 0}}, 4000);
  Is("held two seconds: left, the host heard nothing", held, "", 2100);
  Check(held.bar_ms == 700, "the bar begins once it can't be a short press any more");
  Is("one a little before the other", Play({{100, kBack}, {260, kBoth}, {3000, 0}}, 4000), "", 2260);
  Is("Start first", Play({{100, kStart}, {200, kBoth}, {3000, 0}}, 4000), "", 2200);
  Is("while walking on, the other buttons later", Play({{100, kBoth}, {1000, kBoth | kA}, {1100, kBoth}, {3000, 0}}, 4000),
     "1000:1000 1100:0 ", 2100);
  // Changed their mind: nothing either.
  Is("let go after a second", Play({{100, kBoth}, {1100, 0}}, 4000), "", -1);
  Is("one let go, the other still down", Play({{100, kBoth}, {1100, kBack}, {3500, 0}}, 4000), "", -1);
  // The portal menu.
  const Got tap = Play({{100, kBoth}, {300, 0}}, 1000);
  Is("a short press of both: one short press at the host", tap, "300:30 380:0 ", -1);
  Check(tap.both && tap.bar_ms < 0, "both at once there, and no bar here");
  Is("a short press, not together let go", Play({{100, kBack}, {140, kBoth}, {300, kStart}, {340, 0}}, 1000), "300:30 380:0 ", -1);
  Is("then the hold", Play({{100, kBoth}, {300, 0}, {500, kBoth}, {3000, 0}}, 4000), "300:30 380:0 ", 2500);
  // The other uses of the two.
  Is("Start alone, short", Play({{100, kStart}, {200, 0}}, 1000), "200:10 280:0 ", -1);
  Is("Start alone, long", Play({{100, kStart}, {900, 0}}, 1500), "300:10 900:0 ", -1);
  Is("Back held (the portal menu too)", Play({{100, kBack}, {1500, 0}}, 2000), "300:20 1500:0 ", -1);
  Is("Back + X, as fast as pressed", Play({{100, kBack}, {180, kBack | kX}, {400, 0}}, 1000), "180:4020 400:0 ", -1);
  Is("X held, Back to it", Play({{100, kX}, {300, kX | kBack}, {500, 0}}, 1000), "100:4000 300:4020 500:0 ", -1);
  Is("the second one late: both go through, no leaving", Play({{100, kBack}, {400, kBoth}, {3000, 0}}, 4000), "300:20 400:30 3000:0 ", -1);
  Is("Back, then Start instead", Play({{100, kBack}, {160, kStart}, {220, 0}}, 1000), "160:20 220:10 300:0 ", -1);
  std::printf(failed ? "%d failed\n" : "all passed\n", failed);
  return failed ? 1 : 0;
}
