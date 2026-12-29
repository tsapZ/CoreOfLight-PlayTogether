// The pad's two system calls on Linux. Every controller comes through SDL there (pad_sdl.cpp), an Xbox one too.
#include "input/pad.h"

#include <cerrno>
#include <ctime>

namespace coop::input {

bool ReadPad(int, PadState&) { return false; }

void PollWait(int ms) {
  timespec left{ms / 1000, long(ms % 1000) * 1'000'000};
  while (clock_nanosleep(CLOCK_MONOTONIC, 0, &left, &left) == EINTR) {
  }
}

}  // namespace coop::input
