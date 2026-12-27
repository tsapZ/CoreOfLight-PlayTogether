// The host's side of the network pad (how the friend's controller gets into the game):
// the guest's pad state goes into a small shared memory block that the game's skylanders-portal reads as one more
// controller (its src/portal/network_pad_block.h holds the same layout; keep the two the same). The game makes slot
// 0's guest player 2, slot 1's player 3 and slot 2's player 4; each guest's rumble comes
// back through its own block.
#pragma once

#include <cstddef>
#include <cstdint>

#include "input/pad.h"

namespace coop::input {

// One block per guest slot. Slot 0 keeps the first version's name, so a game whose lib reads one block still gets
// the first guest.
inline constexpr int kNetworkPadSlots = 3;
inline constexpr const wchar_t* kNetworkPadBlockNames[kNetworkPadSlots] = {
    L"Local\\SkylandersNetworkPad", L"Local\\SkylandersNetworkPad2", L"Local\\SkylandersNetworkPad3"};
inline constexpr uint32_t kNetworkPadMagic = 0x534B4E50;  // "SKNP"
inline constexpr uint32_t kNetworkPadVersion = 1;

// Same layout as skylanders-portal's NetworkPadBlock. `sequence` is odd while the block is written.
struct NetworkPadBlock {
  uint32_t magic;
  uint32_t version;
  uint32_t sequence;
  uint32_t connected;     // 1 while a guest is connected
  uint64_t heartbeat_ms;  // GetTickCount64() at the last write; the game counts the pad gone after a second
  uint16_t buttons;
  uint8_t left_trigger;
  uint8_t right_trigger;
  int16_t thumb_lx;
  int16_t thumb_ly;
  int16_t thumb_rx;
  int16_t thumb_ry;
  uint16_t rumble_left;   // written by the game
  uint16_t rumble_right;
  uint32_t rumble_sequence;
};
static_assert(sizeof(NetworkPadBlock) == 48 && offsetof(NetworkPadBlock, buttons) == 24 &&
                  offsetof(NetworkPadBlock, rumble_sequence) == 40,
              "NetworkPadBlock changed: change skylanders-portal's copy too (its tests/network_pad_test.cpp checks the same)");

// Creates a guest slot's block on the host; writes that guest's newest pad state into it.
class NetworkPadWriter {
 public:
  // `slot` 0..kNetworkPadSlots-1; anything else gives a writer that is not ok().
  explicit NetworkPadWriter(int slot = 0);
  ~NetworkPadWriter();
  NetworkPadWriter(const NetworkPadWriter&) = delete;
  NetworkPadWriter& operator=(const NetworkPadWriter&) = delete;

  bool ok() const { return view_ != nullptr; }
  // Another running add-on writes this slot's block already (then not ok()): two writers would mix both guests' pads
  // into one player, and the one ending first would disconnect the other's guest (code review 2026-12-14).
  bool taken() const { return taken_; }
  // The guest's pad (connected) or no guest (disconnected: the game's pad goes away).
  void Write(const PadState& state, bool connected);
  // The game's rumble, and whether it changed since the last call.
  bool Rumble(uint16_t& left, uint16_t& right);

 private:
  void* writer_lock_ = nullptr;  // the slot's named mutex, held while this writer lives
  bool taken_ = false;
  void* mapping_ = nullptr;
  NetworkPadBlock* view_ = nullptr;
  uint32_t rumble_seen_ = 0;
};

}  // namespace coop::input
