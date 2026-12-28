// The host's side of the guest figures: the guest's figure dump goes into a
// second shared memory block next to the network pad, which the game's skylanders-portal reads and puts on its
// software portal as one more figure; what the game writes into that figure comes back through the same block and
// goes to the guest, whose add-on writes it into the guest's own file. skylanders-portal's network figure side holds
// the same layout; keep the two the same.
#pragma once

#include <cstddef>
#include <cstdint>

namespace coop::figures {
struct GuestMarks;  // figures/guest_marks.h
}

namespace coop::input {

// One block per guest slot (--slot, as network_pad_block.h). Slot 0 keeps the first
// name, so a single guest works with every earlier game build.
inline constexpr int kNetworkFiguresSlots = 3;
inline constexpr const wchar_t* kNetworkFiguresBlockNames[kNetworkFiguresSlots] = {
    L"Local\\SkylandersNetworkFigures", L"Local\\SkylandersNetworkFigures2", L"Local\\SkylandersNetworkFigures3"};
inline constexpr const wchar_t* kNetworkFiguresBlockName = kNetworkFiguresBlockNames[0];
inline constexpr uint32_t kNetworkFiguresMagic = 0x534B4E46;  // "SKNF"
// 2 (2026-12-13): the guest's figure list and the game's pick after the version 1 part.
inline constexpr uint32_t kNetworkFiguresVersion = 2;
inline constexpr size_t kFigureSize = 1024;  // a figure dump as the figure files hold it
inline constexpr size_t kGuestListMax = 256;
inline constexpr size_t kGuestNameSize = 60;

// One of the guest's own figures on the list: what the game's catalog needs for the card (no figure
// data), and the guest's name for it.
struct NetworkFigureEntry {
  uint16_t id;                 // the figure's type (its bytes 0x10-0x11)
  uint16_t variant;            // its variant (0x1C-0x1D)
  char name[kGuestNameSize];   // the guest's file name without its extension, UTF-8, NUL-terminated
};
static_assert(sizeof(NetworkFigureEntry) == 64, "the game's layout");

struct NetworkFiguresBlock {
  uint32_t magic;
  uint32_t version;
  uint32_t sequence;  // odd while the add-on writes the request part (request, present, figure)
  uint32_t request;   // counted up per put / take-off
  uint32_t present;   // 1: `figure` goes on; 0: off
  uint8_t figure[kFigureSize];
  uint32_t written_sequence;  // odd while the game writes `written` (two counts per write to the network figure)
  uint8_t written[kFigureSize];
  // Version 2: the guest's own figures for the game's portal menu, and the guest's pick from them there.
  uint32_t list_sequence;  // odd while the add-on writes the list
  uint32_t list_count;
  NetworkFigureEntry list[kGuestListMax];
  uint32_t pick_sequence;  // counted up by the game per pick, after `pick_index`
  int32_t pick_index;      // the list index the guest picked, or -1: the guest's figure off
};
static_assert(sizeof(NetworkFiguresBlock) == 18472, "the game's layout");

// The rest of a list longer than kGuestListMax, right behind the block (2026-12-22, Core of Light #283). The version
// stays 2: a game from before maps only the block and has the first kGuestListMax; a block an older add-on made is
// smaller, then there is no such part. `list_sequence` counts for it too; the picks go on counting (256, 257, ...).
inline constexpr size_t kGuestListMore = 768;
inline constexpr size_t kGuestListAll = kGuestListMax + kGuestListMore;
struct NetworkFiguresLongBlock {
  NetworkFiguresBlock block;
  uint32_t more_count;
  uint32_t reserved;
  NetworkFigureEntry more[kGuestListMore];
};
static_assert(sizeof(NetworkFiguresLongBlock) == 67632, "the game's layout");

// What the listed figures hold, behind that (2026-12-22): the menu showed the host's own file of the same Skylander, its
// level and gold, for the guest's. Again the version stays 2 and the block's size says whether the part is there.
// `has[i]`: list entry i's dump is in `data[i]` (they come one by one after the list, and again after a write into
// the guest's file); all 0 when a new list comes. `data_sequence` is odd while the add-on writes one.
struct NetworkFiguresDataBlock {
  NetworkFiguresLongBlock list;
  uint32_t data_sequence;
  uint32_t reserved;
  uint8_t has[kGuestListAll];
  uint8_t data[kGuestListAll][kFigureSize];
};
static_assert(sizeof(NetworkFiguresDataBlock) == 1117240, "the game's layout");

// The guest's own favourites, picked versions, pins, last played ones and wheel (src/figures/guest_marks.h), behind that
// (2026-12-27); again the block's size says whether the part is there. `marks_sequence` is odd while the add-on writes them,
// `marks_game` the game they were read for (0: there are none). The game writes which one it is into `game` and counts `asked`
// up; a game from before never does, and then the guest isn't asked. What the guest changes in the game comes in
// changes[change_sequence % kMarkChanges], then the count up. skylanders-portal's portal/guest_marks.h has the same.
inline constexpr size_t kMarkText = 128;
inline constexpr size_t kMarkLines = 512;
inline constexpr size_t kMarkPins = 64;
inline constexpr size_t kMarkRecent = 12;
inline constexpr size_t kMarkChanges = 32;
inline constexpr size_t kWheelPlaces = 8;
struct NetworkMarkEntry {
  int16_t figures[2] = {-1, -1};  // places in the guest's list; a Swapper's top and bottom half, else the second is -1
  bool operator==(const NetworkMarkEntry&) const = default;
};
struct NetworkMarkChange {
  uint32_t kind;  // figures::MarkKind
  NetworkMarkEntry figures;
  char text[kMarkText];
};
static_assert(sizeof(NetworkMarkChange) == 136, "the game's layout");
struct NetworkFiguresMarksBlock {
  NetworkFiguresDataBlock data;
  uint32_t marks_sequence;
  uint32_t marks_game;
  uint32_t favourite_count;
  uint32_t version_count;
  uint32_t pinned_count;
  uint32_t recent_count;
  NetworkMarkEntry wheel[kWheelPlaces];
  NetworkMarkEntry pinned[kMarkPins];
  NetworkMarkEntry recent[kMarkRecent];
  char favourites[kMarkLines][kMarkText];
  char versions[kMarkLines][kMarkText];
  uint32_t asked;
  uint32_t game;
  uint32_t change_sequence;
  uint32_t reserved;
  NetworkMarkChange changes[kMarkChanges];
};
static_assert(sizeof(NetworkFiguresMarksBlock) == 1253040, "the game's layout");

// Creates the block on the host, hands the guest's figure to the game and reads back what the game wrote.
class NetworkFiguresWriter {
 public:
  // `name`: the block's name (tests use their own, so they never touch a running game's).
  explicit NetworkFiguresWriter(const wchar_t* name = kNetworkFiguresBlockName);
  ~NetworkFiguresWriter();
  NetworkFiguresWriter(const NetworkFiguresWriter&) = delete;
  NetworkFiguresWriter& operator=(const NetworkFiguresWriter&) = delete;

  bool ok() const { return view_ != nullptr; }
  // The guest's figure on (a kFigureSize dump) or off (nullptr). A few memory writes: fine in a callback.
  void Put(const uint8_t* figure);
  // What the game wrote into the figure since the last call: true and kFigureSize bytes into `out`. The game writes
  // `written` from its own thread before counting up; a copy is kept only if the count didn't move while copying.
  bool TakeWritten(uint8_t* out);
  // The guest's own figures for the game's portal menu (at most kGuestListAll; none: an empty list). Forgets the marks.
  void SetList(const NetworkFigureEntry* entries, size_t count);
  // What list entry `index` holds (a kFigureSize dump). SetList forgets them all.
  void SetData(size_t index, const uint8_t* figure);
  // The game's newest pick since the last call: true and the list index (-1: off) in `index`.
  bool TakePick(int32_t* index);
  // The guest's own lists for `game`, whose places are the list's as it is now; 0: none.
  void SetMarks(uint32_t game, const figures::GuestMarks& marks);
  // The game asked for the guest's lists since the last call: true and its number.
  bool TakeAsked(uint32_t* game);
  // The next change the guest made in the game: true and the change as the game wrote it (not checked).
  bool TakeChange(NetworkMarkChange* change);

 private:
  void* mapping_ = nullptr;
  NetworkFiguresBlock* view_ = nullptr;
  NetworkFiguresDataBlock* data_ = nullptr;  // the same view, when it has the figures' data
  NetworkFiguresLongBlock* long_ = nullptr;  // the same view when it has the longer list's part
  NetworkFiguresMarksBlock* marks_ = nullptr;  // the same view when it has the guest's own lists
  uint32_t asked_seen_ = 0;  // from 0: a game that asked before this add-on started is answered too
  uint32_t change_seen_ = 0;
  uint32_t written_seen_ = 0;
  uint32_t odd_seen_ = 0;            // TakeWritten: the odd count last seen (0 is even: none)
  unsigned long long odd_since_ms_ = 0;  // when it was first seen (GetTickCount64)
  uint32_t pick_seen_ = 0;
};

}  // namespace coop::input
