// SDL's keys as Windows' virtual key codes, which input/keyboard_pad.h asks for: the letters where the player's layout
// has them, as on Windows, and the two sign keys by their place.
#pragma once

#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_scancode.h>

namespace coop::input {

// 0: a key the games' keyboard controller doesn't use.
inline int VirtualKey(SDL_Keycode key, SDL_Scancode place) {
  if (place == SDL_SCANCODE_SEMICOLON) return 0xBA;
  if (place == SDL_SCANCODE_APOSTROPHE) return 0xDE;
  if (key >= SDLK_A && key <= SDLK_Z) return int(key - SDLK_A) + 'A';
  if (key >= SDLK_0 && key <= SDLK_9) return int(key - SDLK_0) + '0';
  switch (key) {
    case SDLK_SPACE: return 0x20;
    case SDLK_BACKSPACE: return 0x08;
    case SDLK_TAB: return 0x09;
    case SDLK_RETURN:
    case SDLK_KP_ENTER: return 0x0D;
    case SDLK_LSHIFT:
    case SDLK_RSHIFT: return 0x10;
    case SDLK_LALT:
    case SDLK_RALT: return 0x12;
    case SDLK_LEFT: return 0x25;
    case SDLK_UP: return 0x26;
    case SDLK_RIGHT: return 0x27;
    case SDLK_DOWN: return 0x28;
    default: break;
  }
  // A layout without Latin letters: their places on an English keyboard.
  if (place >= SDL_SCANCODE_A && place <= SDL_SCANCODE_Z) return int(place - SDL_SCANCODE_A) + 'A';
  if (place >= SDL_SCANCODE_1 && place <= SDL_SCANCODE_9) return int(place - SDL_SCANCODE_1) + '1';
  return 0;
}

}  // namespace coop::input
