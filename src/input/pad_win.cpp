#include "input/pad.h"

#include <windows.h>
#include <Xinput.h>

#include <cmath>

namespace coop::input {

bool ReadPad(int user, PadState& out) {
  XINPUT_STATE state{};
  if (user < 0 || user > 3 || XInputGetState(DWORD(user), &state) != ERROR_SUCCESS) return false;
  out.buttons = state.Gamepad.wButtons;
  out.left_trigger = state.Gamepad.bLeftTrigger;
  out.right_trigger = state.Gamepad.bRightTrigger;
  out.lx = state.Gamepad.sThumbLX;
  out.ly = state.Gamepad.sThumbLY;
  out.rx = state.Gamepad.sThumbRX;
  out.ry = state.Gamepad.sThumbRY;
  return true;
}

PadState TestPattern(int64_t time_us) {
  constexpr double kTwoPi = 6.283185307179586;
  const double turn = double(time_us % 1000000) / 1000000.0;
  PadState pad;
  pad.lx = int16_t(std::lround(std::cos(turn * kTwoPi) * 30000.0));
  pad.ly = int16_t(std::lround(std::sin(turn * kTwoPi) * 30000.0));
  if ((time_us / 250000) % 2 == 0) pad.buttons = XINPUT_GAMEPAD_A;
  return pad;
}

void PollWait(int ms) {
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
  constexpr DWORD CREATE_WAITABLE_TIMER_HIGH_RESOLUTION = 0x00000002;
#endif
  static thread_local HANDLE timer =
      CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  if (timer == nullptr) {
    Sleep(DWORD(ms));
    return;
  }
  LARGE_INTEGER due;
  due.QuadPart = -int64_t(ms) * 10000;  // relative, in 100 ns
  if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
    WaitForSingleObject(timer, INFINITE);
  } else {
    Sleep(DWORD(ms));
  }
}

}  // namespace coop::input
