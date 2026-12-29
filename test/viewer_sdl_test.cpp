// viewer_sdl_test (Linux): the guest's window without a screen (SDL's "dummy" video, software drawing). The picture's
// place, shape and colours on a renderer that can be read back; then the window's thread: every picture is said to be
// shown, only the newest of several, the keys, F11, closing. Exit code 0 when all pass.
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_surface.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "platform/gamescope.h"
#include "video/sdl_picture.h"
#include "video/viewer.h"

namespace {

int failed = 0;
void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failed;
}

// One colour in NV12.
std::vector<uint8_t> Plain(int width, int height, uint8_t y, uint8_t u, uint8_t v) {
  std::vector<uint8_t> nv12(size_t(width) * height * 3 / 2, y);
  for (size_t i = size_t(width) * height; i < nv12.size(); i += 2) {
    nv12[i] = u;
    nv12[i + 1] = v;
  }
  return nv12;
}

bool Near(SDL_Surface* surface, int x, int y, int r, int g, int b) {
  Uint8 at[4] = {};
  SDL_ReadSurfacePixel(surface, x, y, &at[0], &at[1], &at[2], &at[3]);
  const bool ok = std::abs(at[0] - r) <= 4 && std::abs(at[1] - g) <= 4 && std::abs(at[2] - b) <= 4;
  if (!ok) std::printf("     at %d,%d: %d %d %d, wanted %d %d %d\n", x, y, at[0], at[1], at[2], r, g, b);
  return ok;
}

bool Within(int ms, const std::function<bool()>& what) {
  for (int i = 0; i < ms / 5; ++i) {
    if (what()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return what();
}

void Key(SDL_Scancode place, SDL_Keycode key, bool down) {
  SDL_Event event{};
  event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  event.key.scancode = place;
  event.key.key = key;
  event.key.down = down;
  SDL_PushEvent(&event);
}

}  // namespace

int main() {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
  {
    // 16:9 on a square: bars above and below. BT.709, video range: Y 63 U 102 V 240 is red, 173 42 26 green.
    SDL_Surface* surface = SDL_CreateSurface(320, 320, SDL_PIXELFORMAT_XRGB8888);
    SDL_Renderer* renderer = SDL_CreateSoftwareRenderer(surface);
    Check(renderer != nullptr, "a renderer in memory");
    if (!renderer) return 1;
    {
      coop::video::SdlPicture picture(renderer);
      Check(picture.Update(Plain(320, 192, 63, 102, 240), 320, 192), "a picture goes in");
      picture.Draw(320, 180);
      SDL_FlushRenderer(renderer);
      Check(Near(surface, 160, 160, 255, 0, 0), "red is red");
      Check(Near(surface, 2, 160, 255, 0, 0) && Near(surface, 317, 160, 255, 0, 0), "as wide as the window");
      Check(Near(surface, 160, 66, 0, 0, 0) && Near(surface, 160, 254, 0, 0, 0), "black above and below");
      Check(Near(surface, 160, 74, 255, 0, 0) && Near(surface, 160, 246, 255, 0, 0), "its shape kept");
      Check(picture.Update(Plain(64, 64, 173, 42, 26), 64, 64), "another size goes in");
      picture.Draw(64, 64);
      SDL_FlushRenderer(renderer);
      Check(Near(surface, 160, 20, 0, 255, 0), "green is green, over the whole window");
      picture.Draw(64, 64);
      picture.DrawLine("60 FPS");
      SDL_FlushRenderer(renderer);
      Check(Near(surface, 5, 5, 12, 20, 38), "the line's box in the corner");
    }
    {
      coop::video::SdlPicture picture(renderer);
      picture.Update(Plain(64, 64, 173, 42, 26), 64, 64);
      picture.Draw(64, 64);
      picture.DrawNotice("Men\xC3\xBC", 0.5f);
      SDL_FlushRenderer(renderer);
      // Four letters and one on either side, 8 wide: from 136 to 184, 284 to 304 high.
      Check(Near(surface, 137, 285, 46, 110, 190) && Near(surface, 182, 285, 12, 20, 38), "the notice's box, half of it filled");
      Check(Near(surface, 134, 290, 0, 255, 0) && Near(surface, 160, 282, 0, 255, 0) && Near(surface, 160, 306, 0, 255, 0), "and nothing beside it");
      const auto white = [&](int x, int y) {
        Uint8 at[4] = {};
        SDL_ReadSurfacePixel(surface, x, y, &at[0], &at[1], &at[2], &at[3]);
        return at[0] == 255 && at[1] == 255 && at[2] == 255;
      };
      std::string rows[2];  // of the last letter: its two dots, the free row under them
      for (int i = 0; i < 16; ++i) rows[i / 8] += white(168 + i % 8, 290 + i / 8) ? '#' : '.';
      Check(rows[0] == "##..##.." && rows[1] == "........", "an umlaut has its dots");
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
  }

  using coop::platform::UnderGamescope;
  Check(UnderGamescope("gamescope", nullptr) && UnderGamescope(nullptr, "gamescope-0") && UnderGamescope("X:gamescope", ""), "Game Mode");
  Check(!UnderGamescope(nullptr, nullptr) && !UnderGamescope("KDE", "") && !UnderGamescope("notgamescope:GNOME", nullptr), "no Game Mode");
  const auto fullscreen = [] {  // the only window there is
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    const bool yes = count == 1 && (SDL_GetWindowFlags(windows[0]) & SDL_WINDOW_FULLSCREEN);
    SDL_free(windows);
    return yes;
  };
  for (const char* desktop : {"KDE", "gamescope"}) {
    unsetenv("GAMESCOPE_WAYLAND_DISPLAY");
    setenv("XDG_CURRENT_DESKTOP", desktop, 1);
    const bool wanted = std::string(desktop) == "gamescope";
    coop::video::Viewer one;
    std::string why;
    Check(one.Start("viewer_sdl_test", {}, &why) && fullscreen() == wanted, wanted ? "Game Mode: full screen at once" : "a desktop: a window");
  }
  unsetenv("XDG_CURRENT_DESKTOP");

  coop::video::Viewer viewer;
  std::atomic<uint32_t> shown{0}, times{0}, asked{0};
  viewer.SetStats([&] {
    ++asked;
    return std::string("60 FPS");
  }, false);
  std::string error;
  const bool started = viewer.Start("viewer_sdl_test", [&](uint32_t frame) {
    shown = frame;
    ++times;
  }, &error);
  Check(started, "the window opens");
  if (!started) {
    std::printf("     %s\n", error.c_str());
    return 1;
  }
  const auto picture = Plain(1280, 720, 63, 102, 240);
  viewer.Show(picture, 1280, 720, 1280, 720, 1);
  Check(Within(2000, [&] { return shown == 1; }), "the first picture is shown");
  for (uint32_t frame = 2; frame <= 200; ++frame) viewer.Show(picture, 1280, 720, 1280, 720, frame);
  Check(Within(2000, [&] { return shown == 200; }), "the newest of many is shown");
  Check(times < 200, "and older ones left out");
  Check(asked == 0, "no numbers asked for while their line is off");
  Key(SDL_SCANCODE_F3, SDLK_F3, true);
  Check(Within(2000, [&] { return asked >= 2; }), "F3: the line, new by itself while no picture comes");

  Key(SDL_SCANCODE_W, SDLK_W, true);
  Key(SDL_SCANCODE_LSHIFT, SDLK_LSHIFT, true);
  Key(SDL_SCANCODE_RSHIFT, SDLK_RSHIFT, true);
  Key(SDL_SCANCODE_SEMICOLON, SDL_Keycode(0xF6), true);  // a German keyboard's key beside L
  Check(Within(2000, [&] { return viewer.KeyHeld('W') && viewer.KeyHeld(0x10) && viewer.KeyHeld(0xBA); }), "keys are held");
  Key(SDL_SCANCODE_LSHIFT, SDLK_LSHIFT, false);
  Key(SDL_SCANCODE_W, SDLK_W, false);
  Check(Within(2000, [&] { return !viewer.KeyHeld('W'); }) && viewer.KeyHeld(0x10), "one goes up, the other Shift stays");
  SDL_Event event{};
  event.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
  SDL_PushEvent(&event);
  Check(Within(2000, [&] { return viewer.focused(); }), "in front");
  event.type = SDL_EVENT_WINDOW_FOCUS_LOST;
  SDL_PushEvent(&event);
  Check(Within(2000, [&] { return !viewer.focused() && !viewer.KeyHeld(0x10); }), "not in front: no key is held");

  Check(!viewer.closed(), "still open");
  event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
  SDL_PushEvent(&event);
  Check(Within(2000, [&] { return viewer.closed(); }), "closed by the player");
  viewer.Stop();
  std::printf("%d failed\n", failed);
  return failed ? 1 : 0;
}
