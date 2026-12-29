#include "input/pad_reader.h"

#include <cmath>
#include <cstdlib>

namespace coop::input {

namespace {
constexpr uint64_t kSdl = uint64_t(1) << 32;

const char* KindOf(uint16_t vendor) {
#ifndef _WIN32
  if (vendor == 0x045E) return "Xbox";  // on Windows those come through XInput
#endif
  return vendor == 0x054C ? "PlayStation" : vendor == 0x057E ? "Nintendo" : "other";
}
}  // namespace

bool InUse(const PadState& pad) {
  constexpr int kStick = 12000;
  constexpr int kTrigger = 60;
  return pad.buttons != 0 || pad.left_trigger > kTrigger || pad.right_trigger > kTrigger || std::abs(pad.lx) > kStick ||
         std::abs(pad.ly) > kStick || std::abs(pad.rx) > kStick || std::abs(pad.ry) > kStick;
}

PadState TestPattern(int64_t time_us) {
  constexpr double kTwoPi = 6.283185307179586;
  const double turn = double(time_us % 1000000) / 1000000.0;
  PadState pad;
  pad.lx = int16_t(std::lround(std::cos(turn * kTwoPi) * 30000.0));
  pad.ly = int16_t(std::lround(std::sin(turn * kTwoPi) * 30000.0));
  if ((time_us / 250000) % 2 == 0) pad.buttons = 0x1000;  // A
  return pad;
}

bool PadReader::Read(int64_t now_us, PadState& out) {
  struct Found {
    uint64_t id;
    const char* kind;
    PadState state;
  };
  std::vector<Found> found;
  for (int user = 0; user < 4; ++user) {
    if (!xinput_there_[user] && xinput_asked_us_[user] != 0 && now_us - xinput_asked_us_[user] < 1'000'000) continue;
    // The first look at the four a quarter of a second apart, so they never come due together.
    xinput_asked_us_[user] = xinput_asked_us_[user] == 0 ? now_us - user * 250'000 : now_us;
    PadState state;
    xinput_there_[user] = ReadPad(user, state);
    if (xinput_there_[user]) found.push_back({uint64_t(user) + 1, "Xbox", state});
  }
  for (const auto& pad : sdl_.Read()) found.push_back({kSdl + pad.id, KindOf(pad.vendor), pad.state});

  const Found* current = nullptr;
  for (const Found& pad : found)
    if (pad.id == used_) current = &pad;
  if (!current || !InUse(current->state)) {
    for (const Found& pad : found) {
      if (pad.id != used_ && InUse(pad.state)) {
        current = &pad;
        break;
      }
    }
  }
  if (!current && !found.empty()) current = &found.front();
  used_ = current ? current->id : 0;
  kind_ = current ? current->kind : "none";
  if (!current) return false;
  out = current->state;
  return true;
}

}  // namespace coop::input
