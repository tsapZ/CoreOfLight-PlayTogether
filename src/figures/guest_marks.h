// What the guest marked at home, for their portal menu and their swap wheel in the host's game:
// favourites, picked versions, and for the game that runs the pins, the last played ones and the wheel's
// places. The guest's add-on reads them from the portal menu's own list files in the figure folder and sends them once the
// host's game asks; what the guest changes there comes back one change at a time, into the same files.
//
// A figure is only ever its place in the list the guest sent, never a file name; the texts are character and version names.
// Both sides take nothing the other one sends for granted: sizes, counts, places and texts are checked, else the whole
// message is left out.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "input/network_figures_block.h"

namespace coop::figures {

using coop::input::NetworkMarkChange;
using coop::input::NetworkMarkEntry;

inline constexpr uint8_t kMarksWanted = 'U';  // host: the game's number (1 byte, 1 to 6); the guest answers with kMarks
inline constexpr uint8_t kMarks = 'B';        // guest: the lists
inline constexpr uint8_t kMarkChange = 'C';   // host: one change the guest made in the game
inline constexpr size_t kMarksMessageMax = 60'000;  // one message stays under WebRTC's 64 KB, whatever the lists have

enum MarkKind : uint32_t {  // NetworkMarkChange::kind, skylanders-portal's GuestMarkKind
  kMarkFavourite = 1,
  kMarkNoFavourite = 2,
  kMarkVersion = 3,
  kMarkPlayed = 4,
  kMarkPinned = 5,
  kMarkNotPinned = 6,
  kMarkForget = 7,
};

struct GuestMarks {
  std::vector<std::string> favourites;
  std::vector<std::string> versions;  // "<character>\t<version>"
  std::array<NetworkMarkEntry, coop::input::kWheelPlaces> wheel{};  // {-1, -1}: nobody there
  std::vector<NetworkMarkEntry> pinned;
  std::vector<NetworkMarkEntry> recent;  // newest first
  bool operator==(const GuestMarks&) const = default;
};

// Whether a text may be one of the names: not empty, short enough, whole UTF-8, no control character (a version's line has
// exactly one tab, between two names) and nothing a path has (/ \ :). skylanders-portal's IsGuestMarkText.
bool IsMarkText(std::string_view text, bool version);

std::vector<std::byte> MarksWantedMessage(uint32_t game);
std::optional<uint32_t> ParseMarksWanted(const std::vector<std::byte>& data);

std::vector<std::byte> MarksMessage(uint32_t game, const GuestMarks& marks);
// `figures`: how many the guest's list has.
std::optional<GuestMarks> ParseMarks(const std::vector<std::byte>& data, size_t figures, uint32_t& game);

std::vector<std::byte> MarkChangeMessage(const NetworkMarkChange& change);
std::optional<NetworkMarkChange> ParseMarkChange(const std::vector<std::byte>& data, size_t figures);

// The guest's own files: player 1's lists in the figure folder, as the portal menu there writes them.
class GuestMarkFiles {
 public:
  // `figures`: the files of the list, by their places.
  GuestMarkFiles(std::filesystem::path dir, const std::vector<std::filesystem::path>& figures);

  // The lists for this game (1 to 6). What isn't on the figure list is left out, and stays in the files.
  GuestMarks Read(uint32_t game) const;

  enum class Result { kSaved, kNoChange, kRefused, kFailed };
  // One change, at once. Before the first write to a file it is kept as it was in <file>.before-coop.
  Result Apply(const NetworkMarkChange& change, uint32_t game);

 private:
  std::filesystem::path ListFile(std::string_view kind, uint32_t game) const;
  std::filesystem::path ReadFrom(std::string_view kind, uint32_t game) const;
  std::optional<NetworkMarkEntry> EntryOf(std::string_view line) const;
  std::string LineOf(const NetworkMarkEntry& entry) const;
  bool Save(const std::filesystem::path& file, const std::vector<std::string>& lines);

  std::filesystem::path dir_;
  std::vector<std::string> names_;  // relative to dir_, UTF-8, as the portal menu writes them
  std::map<std::string, int16_t, std::less<>> places_;  // by KeyOf(name)
  std::set<std::filesystem::path> kept_;                // files with their copy from this session
};

}  // namespace coop::figures
