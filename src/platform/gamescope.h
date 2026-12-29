// Whether this runs under gamescope, from two variables it sets for every program under it (its src/main.cpp, 3.16):
// XDG_CURRENT_DESKTOP=gamescope and GAMESCOPE_WAYLAND_DISPLAY=<its socket>. Either is enough: a launcher in between may
// have changed one. A gamescope window on a normal desktop counts too, it shows one window the same way. Not asked is
// SteamDeck=1, which is there on a Deck's desktop as well. Header only, for the test.
#pragma once

#include <string_view>

namespace coop::platform {

inline bool UnderGamescope(const char* desktop, const char* display) {
  if (display && *display) return true;
  std::string_view names = desktop ? desktop : "";  // "one:other"
  while (!names.empty()) {
    const size_t colon = names.find(':');
    if (names.substr(0, colon) == "gamescope") return true;
    names = colon == std::string_view::npos ? std::string_view{} : names.substr(colon + 1);
  }
  return false;
}

}  // namespace coop::platform
