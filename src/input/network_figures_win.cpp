// The host's network figures block (network_figures_block.h), Windows.

#include "input/network_figures_block.h"

#include <algorithm>
#include <cstring>

#include <windows.h>

#include "figures/guest_marks.h"

namespace coop::input {

NetworkFiguresWriter::NetworkFiguresWriter(const wchar_t* name) {
  HANDLE mapping =
      CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(NetworkFiguresMarksBlock), name);
  if (!mapping) return;
  // All of it: a running game may still hold the smaller block of an older add-on under this name.
  auto* view = static_cast<NetworkFiguresBlock*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0));
  MEMORY_BASIC_INFORMATION info{};
  if (view && (!VirtualQuery(view, &info, sizeof info) || info.RegionSize < sizeof(NetworkFiguresBlock))) {
    UnmapViewOfFile(view);
    view = nullptr;
  }
  if (!view) {
    CloseHandle(mapping);
    return;
  }
  if (info.RegionSize >= sizeof(NetworkFiguresLongBlock)) long_ = reinterpret_cast<NetworkFiguresLongBlock*>(view);
  if (info.RegionSize >= sizeof(NetworkFiguresDataBlock)) data_ = reinterpret_cast<NetworkFiguresDataBlock*>(view);
  if (info.RegionSize >= sizeof(NetworkFiguresMarksBlock)) marks_ = reinterpret_cast<NetworkFiguresMarksBlock*>(view);
  mapping_ = mapping;
  view_ = view;
  // A run killed in the middle of a write left the sequence odd: even again (as the network pad does).
  if (view_->sequence & 1) InterlockedIncrement(reinterpret_cast<volatile LONG*>(&view_->sequence));
  if (view_->list_sequence & 1) InterlockedIncrement(reinterpret_cast<volatile LONG*>(&view_->list_sequence));
  if (data_ && (data_->data_sequence & 1)) InterlockedIncrement(reinterpret_cast<volatile LONG*>(&data_->data_sequence));
  if (marks_ && (marks_->marks_sequence & 1)) InterlockedIncrement(reinterpret_cast<volatile LONG*>(&marks_->marks_sequence));
  if (marks_) change_seen_ = marks_->change_sequence;
  written_seen_ = view_->written_sequence;
  pick_seen_ = view_->pick_sequence;
  Put(nullptr);         // no figure from an earlier run stays on
  SetList(nullptr, 0);  // nor its list
}

NetworkFiguresWriter::~NetworkFiguresWriter() {
  if (view_) {
    Put(nullptr);
    SetList(nullptr, 0);
    UnmapViewOfFile(view_);
  }
  if (mapping_) CloseHandle(static_cast<HANDLE>(mapping_));
}

void NetworkFiguresWriter::Put(const uint8_t* figure) {
  if (!view_) return;
  InterlockedIncrement(reinterpret_cast<volatile LONG*>(&view_->sequence));  // odd: writing
  MemoryBarrier();
  view_->magic = kNetworkFiguresMagic;
  view_->version = kNetworkFiguresVersion;
  view_->present = figure ? 1 : 0;
  if (figure) std::memcpy(view_->figure, figure, kFigureSize);
  ++view_->request;
  MemoryBarrier();
  InterlockedIncrement(reinterpret_cast<volatile LONG*>(&view_->sequence));  // even: done
}

bool NetworkFiguresWriter::TakeWritten(uint8_t* out) {
  if (!view_) return false;
  const uint32_t before = *reinterpret_cast<volatile const uint32_t*>(&view_->written_sequence);
  if (before == written_seen_) return false;
  if (before & 1) {
    // Odd: the game is copying a write in (two counts per write, skylanders-portal a987d18); a later call takes it.
    // The released games' lib from before that counts once per write, so its count stays odd until the next write:
    // an odd count unchanged for 100 ms is such a finished write (the new lib's copy of 1 KB takes microseconds).
    const unsigned long long now = GetTickCount64();
    if (before != odd_seen_) {
      odd_seen_ = before;
      odd_since_ms_ = now;
      return false;
    }
    if (now - odd_since_ms_ < 100) return false;
  }
  MemoryBarrier();
  std::memcpy(out, view_->written, kFigureSize);
  MemoryBarrier();
  const uint32_t after = *reinterpret_cast<volatile const uint32_t*>(&view_->written_sequence);
  if (after != before) return false;  // the game wrote again meanwhile: the next call takes the newer one
  written_seen_ = before;
  return true;
}

void NetworkFiguresWriter::SetList(const NetworkFigureEntry* entries, size_t count) {
  if (!view_) return;
  SetMarks(0, {});  // their places were the old list's
  const size_t all = entries ? count : 0;
  count = std::min(all, kGuestListMax);
  const size_t more = long_ ? std::min(all - count, kGuestListMore) : 0;
  InterlockedIncrement(reinterpret_cast<volatile LONG*>(&view_->list_sequence));  // odd: writing
  MemoryBarrier();
  if (data_) std::memset(data_->has, 0, sizeof data_->has);  // the old list's
  if (count) std::memcpy(view_->list, entries, count * sizeof(NetworkFigureEntry));
  view_->list_count = static_cast<uint32_t>(count);
  if (long_) {
    if (more) std::memcpy(long_->more, entries + kGuestListMax, more * sizeof(NetworkFigureEntry));
    long_->more_count = static_cast<uint32_t>(more);
  }
  MemoryBarrier();
  InterlockedIncrement(reinterpret_cast<volatile LONG*>(&view_->list_sequence));  // even: done
}

void NetworkFiguresWriter::SetData(size_t index, const uint8_t* figure) {
  if (!data_ || index >= kGuestListAll) return;
  InterlockedIncrement(reinterpret_cast<volatile LONG*>(&data_->data_sequence));  // odd: writing
  MemoryBarrier();
  std::memcpy(data_->data[index], figure, kFigureSize);
  data_->has[index] = 1;
  MemoryBarrier();
  InterlockedIncrement(reinterpret_cast<volatile LONG*>(&data_->data_sequence));  // even: done
}

void NetworkFiguresWriter::SetMarks(uint32_t game, const figures::GuestMarks& marks) {
  if (!marks_) return;
  const auto lines = [](char(*out)[kMarkText], const std::vector<std::string>& texts) {
    const size_t count = std::min(texts.size(), kMarkLines);
    for (size_t i = 0; i < count; ++i) {
      std::memset(out[i], 0, kMarkText);
      std::memcpy(out[i], texts[i].data(), std::min(texts[i].size(), kMarkText - 1));
    }
    return uint32_t(count);
  };
  InterlockedIncrement(reinterpret_cast<volatile LONG*>(&marks_->marks_sequence));  // odd: writing
  MemoryBarrier();
  marks_->marks_game = game;
  marks_->favourite_count = lines(marks_->favourites, marks.favourites);
  marks_->version_count = lines(marks_->versions, marks.versions);
  std::copy(marks.wheel.begin(), marks.wheel.end(), marks_->wheel);
  marks_->pinned_count = uint32_t(std::min(marks.pinned.size(), kMarkPins));
  std::copy_n(marks.pinned.begin(), marks_->pinned_count, marks_->pinned);
  marks_->recent_count = uint32_t(std::min(marks.recent.size(), kMarkRecent));
  std::copy_n(marks.recent.begin(), marks_->recent_count, marks_->recent);
  MemoryBarrier();
  InterlockedIncrement(reinterpret_cast<volatile LONG*>(&marks_->marks_sequence));  // even: done
}

bool NetworkFiguresWriter::TakeAsked(uint32_t* game) {
  if (!marks_) return false;
  const uint32_t now = *reinterpret_cast<volatile const uint32_t*>(&marks_->asked);
  if (now == asked_seen_) return false;
  MemoryBarrier();
  *game = *reinterpret_cast<volatile const uint32_t*>(&marks_->game);
  asked_seen_ = now;
  return true;
}

bool NetworkFiguresWriter::TakeChange(NetworkMarkChange* change) {
  if (!marks_) return false;
  const uint32_t now = *reinterpret_cast<volatile const uint32_t*>(&marks_->change_sequence);
  if (now == change_seen_) return false;
  MemoryBarrier();
  if (now - change_seen_ > kMarkChanges) change_seen_ = now - uint32_t(kMarkChanges);  // the older ones are written over
  std::memcpy(change, &marks_->changes[change_seen_ % kMarkChanges], sizeof *change);
  ++change_seen_;
  return true;
}

bool NetworkFiguresWriter::TakePick(int32_t* index) {
  if (!view_) return false;
  const uint32_t now = *reinterpret_cast<volatile const uint32_t*>(&view_->pick_sequence);
  if (now == pick_seen_) return false;
  MemoryBarrier();
  *index = *reinterpret_cast<volatile const int32_t*>(&view_->pick_index);  // the newest, if it picked twice
  pick_seen_ = now;
  return true;
}

}  // namespace coop::input
