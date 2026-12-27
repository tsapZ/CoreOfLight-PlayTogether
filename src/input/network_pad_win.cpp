// The host's network pad block (network_pad_block.h), Windows.

#include "input/network_pad_block.h"

#include <cstring>

#include <windows.h>

namespace coop::input {

namespace {

// One writer per slot: a named mutex the writer holds while it lives. Not the block itself, which outlives a host (the
// game keeps it open), so CreateFileMapping's ERROR_ALREADY_EXISTS is normal after a restart. A mutex of a host that
// ended without letting go is abandoned and taken over.
constexpr const wchar_t* kWriterLockNames[kNetworkPadSlots] = {L"Local\\SkylandersNetworkPadWriter",
                                                                L"Local\\SkylandersNetworkPadWriter2",
                                                                L"Local\\SkylandersNetworkPadWriter3"};

}  // namespace

NetworkPadWriter::NetworkPadWriter(int slot) {
  if (slot < 0 || slot >= kNetworkPadSlots) return;
  HANDLE lock = CreateMutexW(nullptr, FALSE, kWriterLockNames[slot]);
  if (!lock) return;
  const DWORD got = WaitForSingleObject(lock, 0);
  if (got != WAIT_OBJECT_0 && got != WAIT_ABANDONED) {
    CloseHandle(lock);
    taken_ = got == WAIT_TIMEOUT;
    return;
  }
  writer_lock_ = lock;
  // A block the game already opened (an earlier run of this add-on) is the same named block: opened again.
  HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(NetworkPadBlock),
                                      kNetworkPadBlockNames[slot]);
  if (!mapping) return;  // the destructor lets the slot go
  auto* view = static_cast<NetworkPadBlock*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(NetworkPadBlock)));
  if (!view) {
    CloseHandle(mapping);
    return;
  }
  mapping_ = mapping;
  view_ = view;
  // An earlier run killed in the middle of a write left the sequence odd: even again, or every write from now on
  // would look half-done to the game (lib review 2026-11-29). One writer only, so a plain store is enough.
  if (view_->sequence & 1) {
    InterlockedIncrement(reinterpret_cast<volatile LONG*>(&view_->sequence));
  }
  rumble_seen_ = view_->rumble_sequence;
  Write(PadState{}, false);
}

NetworkPadWriter::~NetworkPadWriter() {
  if (view_) {
    Write(PadState{}, false);
    UnmapViewOfFile(view_);
  }
  if (mapping_) CloseHandle(static_cast<HANDLE>(mapping_));
  if (writer_lock_) {
    ReleaseMutex(static_cast<HANDLE>(writer_lock_));
    CloseHandle(static_cast<HANDLE>(writer_lock_));
  }
}

void NetworkPadWriter::Write(const PadState& state, bool connected) {
  if (!view_) return;
  // Odd while writing: the game keeps only a copy taken between two writes.
  InterlockedIncrement(reinterpret_cast<volatile LONG*>(&view_->sequence));
  MemoryBarrier();
  view_->magic = kNetworkPadMagic;
  view_->version = kNetworkPadVersion;
  view_->connected = connected ? 1 : 0;
  view_->heartbeat_ms = GetTickCount64();
  view_->buttons = state.buttons;
  view_->left_trigger = state.left_trigger;
  view_->right_trigger = state.right_trigger;
  view_->thumb_lx = state.lx;
  view_->thumb_ly = state.ly;
  view_->thumb_rx = state.rx;
  view_->thumb_ry = state.ry;
  MemoryBarrier();
  InterlockedIncrement(reinterpret_cast<volatile LONG*>(&view_->sequence));
}

bool NetworkPadWriter::Rumble(uint16_t& left, uint16_t& right) {
  if (!view_) return false;
  const uint32_t sequence = *reinterpret_cast<volatile const uint32_t*>(&view_->rumble_sequence);
  if (sequence == rumble_seen_) return false;
  rumble_seen_ = sequence;
  MemoryBarrier();
  left = view_->rumble_left;
  right = view_->rumble_right;
  return true;
}

}  // namespace coop::input
