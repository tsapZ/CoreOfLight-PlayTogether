#include "figures/guest_marks.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace coop::figures {

namespace {

namespace fs = std::filesystem;
using coop::input::kMarkLines;
using coop::input::kMarkPins;
using coop::input::kMarkRecent;
using coop::input::kMarkText;

// The games' names in the list files' names, by number (skylanders-portal's GuestMarksGame). The host sends only the number.
constexpr const char* kGames[] = {"Spyro's Adventure", "Giants", "Swap Force", "Trap Team", "SuperChargers", "Imaginators"};
constexpr size_t kLinesMost = 2 * kMarkLines;  // no file grows past this through a host's changes
constexpr uintmax_t kFileMost = 1 << 20;

bool IsGame(uint32_t game) { return game >= 1 && game <= std::size(kGames); }

bool IsUtf8(std::string_view text) {
  for (size_t i = 0; i < text.size();) {
    const auto c = static_cast<unsigned char>(text[i]);
    const size_t more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 9;
    if (more == 9 || i + more >= text.size()) return false;
    for (size_t k = 1; k <= more; ++k) {
      if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) return false;
    }
    i += more + 1;
  }
  return true;
}

// The first figure on the list, the second one too or none, not twice the same.
bool Fits(const NetworkMarkEntry& entry, size_t figures) {
  const auto listed = [&](int16_t at) { return at >= 0 && size_t(at) < figures; };
  return listed(entry.figures[0]) && (entry.figures[1] == -1 || (listed(entry.figures[1]) && entry.figures[1] != entry.figures[0]));
}

bool IsNamed(uint32_t kind) { return kind >= kMarkFavourite && kind <= kMarkVersion; }

std::string_view TextOf(const NetworkMarkChange& change) {
  return {change.text, size_t(std::find(std::begin(change.text), std::end(change.text), '\0') - std::begin(change.text))};
}

bool IsWhole(const NetworkMarkChange& change, size_t figures) {
  if (IsNamed(change.kind)) return IsMarkText(TextOf(change), change.kind == kMarkVersion);
  return change.kind >= kMarkPlayed && change.kind <= kMarkForget && Fits(change.figures, figures);
}

void Put16(std::vector<std::byte>& out, uint32_t value) {
  out.push_back(std::byte(value & 0xFF));
  out.push_back(std::byte(value >> 8 & 0xFF));
}

void PutEntry(std::vector<std::byte>& out, const NetworkMarkEntry& entry) {
  for (const int16_t figure : entry.figures) Put16(out, uint16_t(figure));
}

// A message from the other side, read with its end in view.
struct Reader {
  const std::vector<std::byte>& data;
  size_t at = 1;
  bool ok = true;

  uint32_t Number(int bytes) {
    if (!ok || data.size() - at < size_t(bytes)) {
      ok = false;
      return 0;
    }
    uint32_t value = 0;
    for (int i = 0; i < bytes; ++i) value |= std::to_integer<uint32_t>(data[at + size_t(i)]) << (8 * i);
    at += size_t(bytes);
    return value;
  }
  NetworkMarkEntry Entry() {
    NetworkMarkEntry entry;
    for (int16_t& figure : entry.figures) figure = int16_t(uint16_t(Number(2)));
    return entry;
  }
  std::string Text() {
    const size_t size = Number(1);
    if (!ok || data.size() - at < size) {
      ok = false;
      return {};
    }
    std::string text(reinterpret_cast<const char*>(data.data()) + at, size);
    at += size;
    return text;
  }
  bool Done() const { return ok && at == data.size(); }
};

std::vector<std::string> ReadLines(const fs::path& file) {
  std::vector<std::string> lines;
  std::error_code ec;
  if (const auto size = fs::file_size(file, ec); ec || size > kFileMost) return lines;
  std::ifstream in(file);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    lines.push_back(std::move(line));
  }
  return lines;
}

std::vector<std::string> Texts(const std::vector<std::string>& lines, bool version) {
  std::vector<std::string> out;
  for (const std::string& line : lines) {
    if (IsMarkText(line, version) && out.size() < kMarkLines) out.push_back(line);
  }
  return out;
}

// A file as both ways to write its path have it: "Swap Force\Spyro.dump" and "swap force/spyro.dump" are one on Windows.
std::string KeyOf(std::string_view name) {
  std::string key(name);
  for (char& c : key) c = c == '\\' ? '/' : c >= 'A' && c <= 'Z' ? char(c + 32) : c;
  return key;
}

// The files of a line, "top|bottom".
std::vector<std::string> KeysOf(std::string_view line) {
  std::vector<std::string> keys;
  while (!line.empty()) {
    const size_t end = std::min(line.find('|'), line.size());
    if (end) keys.push_back(KeyOf(line.substr(0, end)));
    line.remove_prefix(std::min(end + 1, line.size()));
  }
  return keys;
}

}  // namespace

bool IsMarkText(std::string_view text, bool version) {
  if (text.empty() || text.size() >= kMarkText || !IsUtf8(text)) return false;
  size_t tabs = 0;
  for (const char c : text) {
    if (c == '\t') {
      ++tabs;
    } else if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F || c == '/' || c == '\\' || c == ':') {
      return false;
    }
  }
  return version ? tabs == 1 && text.front() != '\t' && text.back() != '\t' : tabs == 0;
}

std::vector<std::byte> MarksWantedMessage(uint32_t game) { return {std::byte{kMarksWanted}, std::byte(game)}; }

std::optional<uint32_t> ParseMarksWanted(const std::vector<std::byte>& data) {
  if (data.size() != 2 || data[0] != std::byte{kMarksWanted}) return std::nullopt;
  const uint32_t game = std::to_integer<uint32_t>(data[1]);
  return IsGame(game) ? std::optional(game) : std::nullopt;
}

// The kind, the game (1 byte), the wheel's eight entries, then the pins, the last played ones, the favourites and the versions,
// each a count (2 bytes) and that many: an entry is two places (2 bytes each, 0xFFFF: none), a text its length (1 byte) and its
// bytes. Little endian.
std::vector<std::byte> MarksMessage(uint32_t game, const GuestMarks& marks) {
  std::vector<std::byte> out = {std::byte{kMarks}, std::byte(game)};
  for (const NetworkMarkEntry& entry : marks.wheel) PutEntry(out, entry);
  for (const auto& [list, most] : {std::pair(&marks.pinned, kMarkPins), std::pair(&marks.recent, kMarkRecent)}) {
    const size_t count = std::min(list->size(), most);
    Put16(out, uint32_t(count));
    for (size_t i = 0; i < count; ++i) PutEntry(out, (*list)[i]);
  }
  size_t room = kMarksMessageMax - out.size() - 4;  // the two counts still to come
  for (const auto* list : {&marks.favourites, &marks.versions}) {
    size_t count = 0;
    for (size_t used = 0; count < std::min(list->size(), kMarkLines); ++count) {
      used += 1 + (*list)[count].size();
      if (used > room) break;
    }
    Put16(out, uint32_t(count));
    for (size_t i = 0; i < count; ++i) {
      const std::string& text = (*list)[i];
      out.push_back(std::byte(text.size()));
      for (const char c : text) out.push_back(std::byte(c));
      room -= 1 + text.size();
    }
  }
  return out;
}

std::optional<GuestMarks> ParseMarks(const std::vector<std::byte>& data, size_t figures, uint32_t& game) {
  if (data.size() < 2 || data.size() > kMarksMessageMax || data[0] != std::byte{kMarks}) return std::nullopt;
  Reader in{data};
  GuestMarks marks;
  game = in.Number(1);
  if (!IsGame(game)) return std::nullopt;
  for (NetworkMarkEntry& entry : marks.wheel) {
    entry = in.Entry();
    if (entry != NetworkMarkEntry{} && !Fits(entry, figures)) return std::nullopt;
  }
  for (const auto& [list, most] : {std::pair(&marks.pinned, kMarkPins), std::pair(&marks.recent, kMarkRecent)}) {
    const size_t count = in.Number(2);
    if (count > most) return std::nullopt;
    for (size_t i = 0; i < count; ++i) {
      list->push_back(in.Entry());
      if (!in.ok || !Fits(list->back(), figures)) return std::nullopt;
    }
  }
  for (auto* list : {&marks.favourites, &marks.versions}) {
    const size_t count = in.Number(2);
    if (count > kMarkLines) return std::nullopt;
    for (size_t i = 0; i < count; ++i) {
      list->push_back(in.Text());
      if (!in.ok || !IsMarkText(list->back(), list == &marks.versions)) return std::nullopt;
    }
  }
  return in.Done() ? std::optional(std::move(marks)) : std::nullopt;
}

// The kind, which change (1 byte), then the text or the entry, as above.
std::vector<std::byte> MarkChangeMessage(const NetworkMarkChange& change) {
  std::vector<std::byte> out = {std::byte{kMarkChange}, std::byte(change.kind)};
  if (IsNamed(change.kind)) {
    const std::string_view text = TextOf(change);
    out.push_back(std::byte(text.size()));
    for (const char c : text) out.push_back(std::byte(c));
  } else {
    PutEntry(out, change.figures);
  }
  return out;
}

std::optional<NetworkMarkChange> ParseMarkChange(const std::vector<std::byte>& data, size_t figures) {
  if (data.size() < 3 || data[0] != std::byte{kMarkChange}) return std::nullopt;
  Reader in{data};
  NetworkMarkChange change{};
  change.kind = in.Number(1);
  if (IsNamed(change.kind)) {
    const std::string text = in.Text();
    if (text.size() >= kMarkText || !IsMarkText(text, change.kind == kMarkVersion)) return std::nullopt;
    std::memcpy(change.text, text.data(), text.size());
    change.figures = {};
  } else {
    change.figures = in.Entry();
  }
  return in.Done() && IsWhole(change, figures) ? std::optional(change) : std::nullopt;
}

GuestMarkFiles::GuestMarkFiles(fs::path dir, const std::vector<fs::path>& figures) : dir_(std::move(dir)) {
  for (const fs::path& figure : figures) {
    const std::u8string name = figure.lexically_relative(dir_).u8string();
    names_.emplace_back(name.begin(), name.end());
    places_.try_emplace(KeyOf(names_.back()), int16_t(names_.size() - 1));
  }
}

fs::path GuestMarkFiles::ListFile(std::string_view kind, uint32_t game) const {
  return dir_ / ("portal_menu_" + std::string(kind) + "_p1" + (game ? "_" + std::string(kGames[game - 1]) : std::string()) + ".txt");
}

// The game's own list, or the one all games shared before, while this game hasn't written its own yet.
fs::path GuestMarkFiles::ReadFrom(std::string_view kind, uint32_t game) const {
  std::error_code ec;
  const fs::path own = ListFile(kind, game);
  return fs::exists(own, ec) ? own : ListFile(kind, 0);
}

std::optional<NetworkMarkEntry> GuestMarkFiles::EntryOf(std::string_view line) const {
  const std::vector<std::string> keys = KeysOf(line);
  if (keys.empty() || keys.size() > 2) return std::nullopt;
  NetworkMarkEntry entry;
  for (size_t i = 0; i < keys.size(); ++i) {
    const auto it = places_.find(keys[i]);
    if (it == places_.end()) return std::nullopt;
    entry.figures[i] = it->second;
  }
  return Fits(entry, names_.size()) ? std::optional(entry) : std::nullopt;
}

std::string GuestMarkFiles::LineOf(const NetworkMarkEntry& entry) const {
  std::string line = names_[size_t(entry.figures[0])];
  if (entry.figures[1] >= 0) line += "|" + names_[size_t(entry.figures[1])];
  return line;
}

GuestMarks GuestMarkFiles::Read(uint32_t game) const {
  GuestMarks marks;
  if (!IsGame(game)) return marks;
  marks.favourites = Texts(ReadLines(ListFile("favourites", 0)), false);
  marks.versions = Texts(ReadLines(ListFile("versions", 0)), true);
  const auto entries = [&](std::string_view kind, size_t most) {
    std::vector<NetworkMarkEntry> out;
    for (const std::string& line : ReadLines(ReadFrom(kind, game))) {
      const auto entry = EntryOf(line);
      if (entry && out.size() < most && std::find(out.begin(), out.end(), *entry) == out.end()) out.push_back(*entry);
    }
    return out;
  };
  marks.pinned = entries("pinned", kMarkPins);
  marks.recent = entries("recent", kMarkRecent);
  const std::vector<std::string> places = ReadLines(ListFile("wheel", 0));
  for (size_t i = 0; i < std::min(places.size(), marks.wheel.size()); ++i) {
    if (const auto entry = EntryOf(places[i])) marks.wheel[i] = *entry;
  }
  return marks;
}

bool GuestMarkFiles::Save(const fs::path& file, const std::vector<std::string>& lines) {
  std::error_code ec;
  if (!kept_.contains(file)) {
    fs::path copy = file;
    copy += ".before-coop";
    if (fs::exists(file, ec)) fs::copy_file(file, copy, fs::copy_options::overwrite_existing, ec);
    if (ec) return false;
    kept_.insert(file);
  }
  // Through a file next to it, as the figures' (guest_figure.cpp).
  fs::path temp = file;
  temp += ".coop-tmp";
  bool written = false;
  {
    std::ofstream out(temp, std::ios::trunc);
    for (const std::string& line : lines) out << line << "\n";
    out.flush();
    written = static_cast<bool>(out);
  }
  if (written) fs::rename(temp, file, ec);
  if (!written || ec) {
    fs::remove(temp, ec);
    return false;
  }
  return true;
}

GuestMarkFiles::Result GuestMarkFiles::Apply(const NetworkMarkChange& change, uint32_t game) {
  if (!IsGame(game) || !IsWhole(change, names_.size())) return Result::kRefused;
  const auto no_blanks = [](std::vector<std::string> lines) {
    std::erase_if(lines, [](const std::string& line) { return line.empty(); });
    return lines;
  };
  if (IsNamed(change.kind)) {
    const std::string text(TextOf(change));
    const fs::path file = ListFile(change.kind == kMarkVersion ? "versions" : "favourites", 0);
    std::error_code ec;
    // One we can't read whole stays as it is.
    if (const auto size = fs::file_size(file, ec); !ec && size > kFileMost) return Result::kRefused;
    std::vector<std::string> lines = no_blanks(ReadLines(file));
    const std::vector<std::string> before = lines;
    if (change.kind == kMarkNoFavourite) {
      std::erase(lines, text);
    } else {
      const std::string character = text.substr(0, text.find('\t') + 1);  // a version's, with its tab
      const auto it = change.kind == kMarkVersion
                          ? std::find_if(lines.begin(), lines.end(), [&](const std::string& line) { return line.starts_with(character); })
                          : std::find(lines.begin(), lines.end(), text);
      if (it != lines.end()) {
        *it = text;
      } else if (lines.size() >= kLinesMost) {
        return Result::kRefused;
      } else {
        lines.push_back(text);
      }
    }
    if (lines == before) return Result::kNoChange;
    return Save(file, lines) ? Result::kSaved : Result::kFailed;
  }
  const std::string line = LineOf(change.figures);
  const std::vector<std::string> keys = KeysOf(line);
  bool changed = false;
  for (const std::string_view kind : {std::string_view("recent"), std::string_view("pinned")}) {
    if (change.kind != kMarkForget && (change.kind == kMarkPlayed) != (kind == "recent")) continue;
    std::vector<std::string> lines = no_blanks(ReadLines(ReadFrom(kind, game)));
    const std::vector<std::string> before = lines;
    if (change.kind == kMarkPlayed) {
      // A file is in one entry only, as the portal menu keeps it.
      std::erase_if(lines, [&](const std::string& old) {
        const std::vector<std::string> has = KeysOf(old);
        return std::any_of(has.begin(), has.end(), [&](const std::string& key) { return std::find(keys.begin(), keys.end(), key) != keys.end(); });
      });
      lines.insert(lines.begin(), line);
      if (lines.size() > kMarkRecent) lines.resize(kMarkRecent);
    } else {
      const auto same = [&](const std::string& old) { return KeysOf(old) == keys; };
      if (change.kind != kMarkPinned) {
        std::erase_if(lines, same);
      } else if (std::none_of(lines.begin(), lines.end(), same)) {
        if (lines.size() >= kLinesMost) return Result::kRefused;
        lines.push_back(line);
      }
    }
    if (lines == before) continue;
    if (!Save(ListFile(kind, game), lines)) return Result::kFailed;
    changed = true;
  }
  return changed ? Result::kSaved : Result::kNoChange;
}

}  // namespace coop::figures
