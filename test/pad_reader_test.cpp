// pad_reader_test: the guest's controllers without a real one. SDL's virtual joysticks stand in for a DualSense and a
// Switch Pro pad: every button by place, the sticks' direction, the triggers, the change to the pad in use, one that is
// pulled out. An Xbox pad connected to this PC may be there too: it only counts while somebody presses something on it.
// Exit code 0 when all pass.
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_joystick.h>

#include <cstdio>
#include <cstring>

#include "input/pad_reader.h"

using coop::input::PadReader;
using coop::input::PadState;

namespace {
int failed = 0;
void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failed;
}

struct Virtual {
  SDL_JoystickID id = 0;
  SDL_Joystick* stick = nullptr;
  Virtual(uint16_t vendor, uint16_t product, const char* name) {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id = vendor;
    desc.product_id = product;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = name;
    id = SDL_AttachVirtualJoystick(&desc);
    stick = id ? SDL_OpenJoystick(id) : nullptr;
    for (const int trigger : {SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER}) Axis(trigger, -32768);
  }
  void Button(int button, bool down) { SDL_SetJoystickVirtualButton(stick, button, down); }
  void Axis(int axis, int value) { SDL_SetJoystickVirtualAxis(stick, axis, Sint16(value)); }
  void Unplug() {
    SDL_CloseJoystick(stick);
    SDL_DetachVirtualJoystick(id);
  }
};
}  // namespace

int main() {
  int64_t now = 10'000'000;
  PadReader reader;  // starts SDL
  PadState pad;
  const auto read = [&] {
    now += 4000;
    pad = {};
    return reader.Read(now, pad);
  };

  Virtual sony(0x054C, 0x0CE6, "DualSense stand-in");
  Check(sony.stick != nullptr, "a virtual DualSense is there");
  if (!sony.stick) return 1;

  static constexpr struct {
    int button;
    uint16_t bit;
    const char* name;
  } kButtons[] = {{SDL_GAMEPAD_BUTTON_SOUTH, 0x1000, "cross is A"},
                  {SDL_GAMEPAD_BUTTON_EAST, 0x2000, "circle is B"},
                  {SDL_GAMEPAD_BUTTON_WEST, 0x4000, "square is X"},
                  {SDL_GAMEPAD_BUTTON_NORTH, 0x8000, "triangle is Y"},
                  {SDL_GAMEPAD_BUTTON_BACK, 0x0020, "create is Back"},
                  {SDL_GAMEPAD_BUTTON_START, 0x0010, "options is Start"},
                  {SDL_GAMEPAD_BUTTON_LEFT_STICK, 0x0040, "L3"},
                  {SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0x0080, "R3"},
                  {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0x0100, "L1"},
                  {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0x0200, "R1"},
                  {SDL_GAMEPAD_BUTTON_DPAD_UP, 0x0001, "up"},
                  {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0x0002, "down"},
                  {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0x0004, "left"},
                  {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0x0008, "right"},
                  {SDL_GAMEPAD_BUTTON_GUIDE, 0x0400, "the PS button is Guide"},
                  {SDL_GAMEPAD_BUTTON_TOUCHPAD, 0x0400, "the touchpad is Guide"}};
  for (const auto& button : kButtons) {
    sony.Button(button.button, true);
    const bool there = read();
    Check(there && pad.buttons == button.bit, button.name);
    sony.Button(button.button, false);
    read();
  }
  Check(std::strcmp(reader.Kind(), "PlayStation") == 0, "it says PlayStation");
  Check(pad == PadState{} || pad.buttons == 0, "nothing stays pressed");

  sony.Axis(SDL_GAMEPAD_AXIS_LEFTY, -32768);  // SDL: up is minus
  sony.Axis(SDL_GAMEPAD_AXIS_LEFTX, 32767);
  read();
  Check(pad.ly == 32767 && pad.lx == 32767, "the left stick up and right, all the way");
  sony.Axis(SDL_GAMEPAD_AXIS_LEFTY, 32767);
  sony.Axis(SDL_GAMEPAD_AXIS_LEFTX, 0);
  read();
  Check(pad.ly == -32767, "the left stick down");
  sony.Axis(SDL_GAMEPAD_AXIS_LEFTY, 0);
  sony.Axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
  read();
  Check(pad.right_trigger == 255 && pad.left_trigger == 0, "R2 pulled, L2 not");
  sony.Axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
  read();
  Check(pad.right_trigger == 0, "R2 let go");

  Virtual nintendo(0x057E, 0x2009, "Switch Pro stand-in");
  read();
  Check(std::strcmp(reader.Kind(), "PlayStation") == 0, "a second pad alone changes nothing");
  sony.Button(SDL_GAMEPAD_BUTTON_SOUTH, true);
  nintendo.Button(SDL_GAMEPAD_BUTTON_EAST, true);
  read();
  Check(pad.buttons == 0x1000, "both pressed: the one in use stays");
  sony.Button(SDL_GAMEPAD_BUTTON_SOUTH, false);
  read();
  Check(std::strcmp(reader.Kind(), "Nintendo") == 0 && pad.buttons == 0x2000, "pressing on the other one changes to it");
  nintendo.Button(SDL_GAMEPAD_BUTTON_EAST, false);
  nintendo.Unplug();
  const bool there = read();
  Check(there && std::strcmp(reader.Kind(), "Nintendo") != 0 && pad.buttons == 0, "pulled out: another one takes over");
  sony.Unplug();
  read();
  Check(std::strcmp(reader.Kind(), "PlayStation") != 0, "none of them left");

  std::printf("%s\n", failed ? "FAILED" : "all good");
  return failed ? 1 : 0;
}
