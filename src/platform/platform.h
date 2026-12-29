// What the program (src/probe/main.cpp) asks of the system beside its window, sound, pads and pictures: platform_win.cpp
// and platform_linux.cpp.
#pragma once

#include <cstdio>
#include <filesystem>
#include <string>

namespace coop::platform {

// Whether this system can share a game (the game's picture, its sound, an encoder). Linux: joining only for now.
#ifdef _WIN32
inline constexpr bool kCanShareGame = true;
#else
inline constexpr bool kCanShareGame = false;
#endif

// First thing in main: a crash says where it was, as CRASH lines on the output (the launcher keeps them for a report).
void SayCrashes();

// The add-on above the game, and its frame loop above its other threads.
void RaisePriority();
void RaiseThreadPriority();
// Waits as short as a millisecond (Windows' own tick is 15.6 ms).
void PreciseTimers();

struct LocalTime {
  int year, month, day, hour, minute, second, millisecond;
};
LocalTime Now();

// The folder of this program's file; empty when the system doesn't say.
std::filesystem::path ProgramFolder();
// fopen(path, "w") for any path.
FILE* OpenForWriting(const std::filesystem::path& path);

// main's argument `index` in UTF-8.
std::string Utf8Argument(int index, char** argv);

// The launcher's "END" on the pipe (its Kick): this friend's session ends on purpose. Looked at now and then from the
// host's own loops, never waited for: a thread left in a read would hold the input's lock at the program's end.
// `gone_too`: also when Core of Light itself is gone (its end of the pipe closed). Before a shared game runs nothing else would end this
// program for up to half an hour, with the router's port open; the same for two own copies all the time. A shared game that runs goes on
// until its window closes. One thread only.
bool AskedToEnd(bool gone_too = false);

// From here on the system's request to end (SIGTERM: Steam's "Exit game", a shutdown) counts as the launcher's "END" for
// AskedToEnd, and a wait for a code ends too. A second one ends the program at once. Windows has no such request.
void EndWhenTold();

// Under gamescope, the program that shows the games in a Steam Deck's Game Mode: one window at a time, over the whole
// screen, and nothing to resize or close it with.
bool GameMode();

// Whether a guest can leave with the controller alone (input/leave_hold.h). Not on Windows: a window there has its cross.
#ifdef _WIN32
inline constexpr bool kPadLeaves = false;
#else
inline constexpr bool kPadLeaves = true;
#endif

// Ends the process at once, without the libraries' own goodbye.
[[noreturn]] void EndNow(int code);

}  // namespace coop::platform
