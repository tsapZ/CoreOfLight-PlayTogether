#include "input/pad_sdl.h"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>

#include <algorithm>
#include <cstring>

#include "platform/sdl_start.h"

namespace coop::input {

struct SdlPads::Open {
  SDL_JoystickID id = 0;
  SDL_Gamepad* pad = nullptr;  // null: an XInput pad, left to pad_win.cpp
};

SdlPads::SdlPads() {
  std::lock_guard lock(platform::SdlStartLock());
  // The stream's window may be behind another one, as with XInput. A thread of SDL's own for the device messages: this
  // program has no SDL window whose messages it could wait for.
  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
#ifdef _WIN32
  SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");
  // Xbox pads through SDL's XInput part only (its path says so, see below), never a second time another way.
  SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");
  SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "0");
  SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_XBOX, "0");
#endif
  ready_ = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
}

SdlPads::~SdlPads() {
  for (const Open& open : open_)
    if (open.pad) SDL_CloseGamepad(open.pad);
  std::lock_guard lock(platform::SdlStartLock());
  if (ready_) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

const std::vector<SdlPads::Pad>& SdlPads::Read() {
  pads_.clear();
  if (!ready_) return pads_;
  SDL_UpdateGamepads();
  int count = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&count);
  // Gone ones first.
  std::erase_if(open_, [&](const Open& open) {
    if (ids && std::find(ids, ids + count, open.id) != ids + count) return false;
    if (open.pad) SDL_CloseGamepad(open.pad);
    return true;
  });
  for (int i = 0; ids && i < count; ++i) {
    if (std::any_of(open_.begin(), open_.end(), [&](const Open& open) { return open.id == ids[i]; })) continue;
    const char* path = SDL_GetGamepadPathForID(ids[i]);
    const bool xinput = path && std::strncmp(path, "XInput#", 7) == 0;
    SDL_Gamepad* pad = xinput ? nullptr : SDL_OpenGamepad(ids[i]);
    if (!xinput && !pad) continue;  // busy just now: the next round tries again
    open_.push_back({ids[i], pad});
  }
  SDL_free(ids);
  // Nobody reads the controllers' events; on Linux the others are the window's (video/viewer_sdl.cpp).
  SDL_FlushEvents(SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED);
#ifdef _WIN32
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
#endif

  for (const Open& open : open_) {
    if (!open.pad || !SDL_GamepadConnected(open.pad)) continue;
    Pad out;
    out.id = open.id;
    out.vendor = SDL_GetGamepadVendor(open.pad);
    out.product = SDL_GetGamepadProduct(open.pad);
    // By place, as the games do it: the lowest of the four buttons is A on every pad.
    static constexpr struct {
      SDL_GamepadButton from;
      uint16_t to;  // XINPUT_GAMEPAD_*
    } kButtons[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, 0x1000},         {SDL_GAMEPAD_BUTTON_EAST, 0x2000},
        {SDL_GAMEPAD_BUTTON_WEST, 0x4000},          {SDL_GAMEPAD_BUTTON_NORTH, 0x8000},
        {SDL_GAMEPAD_BUTTON_BACK, 0x0020},          {SDL_GAMEPAD_BUTTON_START, 0x0010},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, 0x0040},    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0x0080},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0x0100}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0x0200},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, 0x0001},       {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0x0002},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0x0004},     {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0x0008},
        // The game takes both as the button that opens the portal menu, as on a pad at its own PC (rexglue-sdk,
        // sdl_input_driver.cpp). Left out, a guest with a PS5 pad pressed the touchpad and nothing came (2026-12-23).
        {SDL_GAMEPAD_BUTTON_GUIDE, 0x0400},         {SDL_GAMEPAD_BUTTON_TOUCHPAD, 0x0400}};
    for (const auto& button : kButtons)
      if (SDL_GetGamepadButton(open.pad, button.from)) out.state.buttons |= button.to;
    const auto axis = [&](SDL_GamepadAxis which) { return int(SDL_GetGamepadAxis(open.pad, which)); };
    const auto trigger = [&](SDL_GamepadAxis which) { return uint8_t(std::clamp(axis(which) * 255 / 32767, 0, 255)); };
    const auto up = [&](SDL_GamepadAxis which) { return int16_t(std::clamp(-axis(which), -32768, 32767)); };  // XInput: up +
    out.state.left_trigger = trigger(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    out.state.right_trigger = trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    out.state.lx = int16_t(axis(SDL_GAMEPAD_AXIS_LEFTX));
    out.state.ly = up(SDL_GAMEPAD_AXIS_LEFTY);
    out.state.rx = int16_t(axis(SDL_GAMEPAD_AXIS_RIGHTX));
    out.state.ry = up(SDL_GAMEPAD_AXIS_RIGHTY);
    pads_.push_back(out);
  }
  return pads_;
}

}  // namespace coop::input
