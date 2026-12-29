// The messages on the "input" and "control" data channels: their kinds (the first byte) and those that go over as a
// struct. A struct is sent as it lies in memory, so its layout is the protocol: Windows and Linux, x86-64 and ARM64 all
// lay these out the same (little endian, every field at a multiple of its size), and the static_asserts below stop a
// compiler or a change that doesn't. test/session_messages_test.cpp compares the bytes with ones a Windows build made.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "figures/guest_marks.h"
#include "input/pad.h"
#include "net/game_link.h"
#include "peer_report.h"
#include "who.h"

namespace coop::messages {

// Messages on the input channel, first byte the kind.
enum : uint8_t { kPing = 'P', kFrameShown = 'F', kSoundHeard = 'S', kPad = 'X', kLineRtt = 'T' };
// Messages on the control channel (reliable, in order), first byte the kind: the guest's figure
// kFigurePut (guest) and kFigureWritten (host) carry the whole figure after the kind;
// kFigureOff takes it off (the host's game also takes it off when the add-on ends).
enum : uint8_t { kFigurePut = 'G', kFigureOff = 'O', kFigureWritten = 'W', kFigureList = 'L', kFigurePick = 'P', kFigureListMore = 'E',
                kFigureData = 'D' };
// kQuit (host, the kind alone): the host ends on purpose (its game closed, its run is over), sent just before the
// control channel closes, so the guest tells it from a dropped connection (Core of Light #65: "Join again" only
// after a drop).
constexpr uint8_t kGameParty = 'Y';  // the control channel: a game's session description, for two own copies (net/game_link.h)
constexpr uint8_t kQuit = 'Q';
// Every kind on the control channel has its own letter. kGameParty was 'L' until 2026-12-22, the figure list's: the
// host took each guest's list for a session description and the guest saw only the host's figures (Core of Light #283).
constexpr bool AllDifferent(std::initializer_list<uint8_t> kinds) {
  for (auto a = kinds.begin(); a != kinds.end(); ++a) {
    for (auto b = a + 1; b != kinds.end(); ++b) {
      if (*a == *b) return false;
    }
  }
  return true;
}
static_assert(AllDifferent({kFigurePut, kFigureOff, kFigureWritten, kFigureList, kFigurePick, kFigureListMore, kFigureData, kGameParty,
                            kQuit, coop::kWho, coop::kReport, coop::net::kOwnGame, coop::figures::kMarksWanted, coop::figures::kMarks,
                            coop::figures::kMarkChange}));

// The guest's whole pad state (src/input/pad.h): on every change and at least every 50 ms.
struct PadMessage {
  uint8_t kind = kPad;
  uint32_t seq = 0;
  int64_t sent_us = 0;
  coop::input::PadState state;
};
struct SoundHeard {
  uint8_t kind = kSoundHeard;
  uint32_t seq = 0;  // the 10 ms frame's number (its RTP timestamp / 480)
};
struct Ping {
  uint8_t kind = kPing;
  uint32_t seq = 0;
  int64_t sent_us = 0;
};
// Host to guest, twice a second while the game's picture runs: the round trip its pings measure (a running mean), for
// the guest's stats line. An older guest skips it.
struct LineRtt {
  uint8_t kind = kLineRtt;
  uint32_t rtt_us = 0;
};
struct FrameShown {
  uint8_t kind = kFrameShown;
  uint32_t frame = 0;
  uint32_t decode_us = 0;
  int64_t received_us = 0;  // when the guest got the frame (one PC in the tests: the same clock as the host's)
  int64_t decode_start_us = 0;
  int64_t first_us = 0;  // when its first packet came (the rate controller: the queue ahead, not the frame's size)
};

static_assert(std::endian::native == std::endian::little, "the numbers go over as they lie in memory");
static_assert(sizeof(coop::input::PadState) == 12 && offsetof(coop::input::PadState, left_trigger) == 2 &&
              offsetof(coop::input::PadState, lx) == 4 && offsetof(coop::input::PadState, ry) == 10);
static_assert(sizeof(PadMessage) == 32 && offsetof(PadMessage, seq) == 4 && offsetof(PadMessage, sent_us) == 8 &&
              offsetof(PadMessage, state) == 16);
static_assert(sizeof(SoundHeard) == 8 && offsetof(SoundHeard, seq) == 4);
static_assert(sizeof(Ping) == 16 && offsetof(Ping, seq) == 4 && offsetof(Ping, sent_us) == 8);
static_assert(sizeof(LineRtt) == 8 && offsetof(LineRtt, rtt_us) == 4);
static_assert(sizeof(FrameShown) == 40 && offsetof(FrameShown, frame) == 4 && offsetof(FrameShown, decode_us) == 8 &&
              offsetof(FrameShown, received_us) == 16 && offsetof(FrameShown, decode_start_us) == 24 &&
              offsetof(FrameShown, first_us) == 32);

template <typename T>
std::vector<std::byte> Pack(const T& value) {
  std::vector<std::byte> data(sizeof value);
  std::memcpy(data.data(), &value, sizeof value);
  return data;
}

template <typename T>
bool Unpack(const std::vector<std::byte>& data, T& value) {
  if (data.size() != sizeof value) return false;
  std::memcpy(&value, data.data(), sizeof value);
  return true;
}

// A message an older copy may send shorter (fields were added at its end): at least `oldest` bytes, the missing
// fields keep their defaults. No version check between host and guest, so both sizes come in.
template <typename T>
bool UnpackGrown(const std::vector<std::byte>& data, T& value, size_t oldest) {
  if (data.size() < oldest || data.size() > sizeof value) return false;
  value = T{};
  std::memcpy(&value, data.data(), data.size());
  return true;
}

}  // namespace coop::messages
