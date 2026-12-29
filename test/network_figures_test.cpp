// The guest figures without a game or a connection: the host's block handshake against a
// stand-in game side, and the guest's file write-back. Prints each failed check; exit code 0 when all pass.

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

#include "figures/guest_figure.h"
#include "figures/guest_marks.h"
#include "input/network_figures_block.h"

namespace {

int g_failed = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::printf("FAILED line %d: %s\n", __LINE__, #cond);             \
      ++g_failed;                                                       \
    }                                                                   \
  } while (0)

coop::figures::FigureBytes MakeFigure(uint8_t serial, uint8_t fill) {
  coop::figures::FigureBytes bytes{};
  for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(fill + i);
  bytes[0] = serial;  // block 0: the tag's serial
  return bytes;
}

std::vector<uint8_t> ReadAll(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

void WriteAll(const std::filesystem::path& path, const uint8_t* data, size_t size) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
}

#ifdef _WIN32
constexpr wchar_t kTestBlock[] = L"Local\\SkylandersNetworkFiguresTest";

void BlockHandshake() {
  using coop::input::NetworkFiguresBlock;
  coop::input::NetworkFiguresWriter writer(kTestBlock);
  CHECK(writer.ok());
  if (!writer.ok()) return;

  // The game's side: the same named block.
  HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, kTestBlock);
  CHECK(mapping != nullptr);
  if (!mapping) return;
  auto* game = static_cast<NetworkFiguresBlock*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(NetworkFiguresBlock)));
  CHECK(game != nullptr);
  if (!game) {
    CloseHandle(mapping);
    return;
  }

  CHECK(game->magic == coop::input::kNetworkFiguresMagic);
  CHECK(game->version == coop::input::kNetworkFiguresVersion);
  CHECK((game->sequence & 1) == 0);
  CHECK(game->present == 0);  // a new writer takes any earlier figure off

  const auto figure = MakeFigure(0x11, 3);
  const uint32_t request = game->request;
  writer.Put(figure.data());
  CHECK((game->sequence & 1) == 0);
  CHECK(game->present == 1);
  CHECK(game->request == request + 1);
  CHECK(std::memcmp(game->figure, figure.data(), figure.size()) == 0);

  // Nothing written yet.
  coop::figures::FigureBytes taken{};
  CHECK(!writer.TakeWritten(taken.data()));

  // The game writes the figure (more XP), as the lib's WriteNetworkFigureBack does: the count odd while it copies.
  // The add-on takes it once, and not while the count is odd.
  auto written = figure;
  written[0x90] = 0x42;
  ++game->written_sequence;
  MemoryBarrier();
  std::memcpy(game->written, written.data(), written.size());
  CHECK(!writer.TakeWritten(taken.data()));  // still copying
  MemoryBarrier();
  ++game->written_sequence;
  CHECK(writer.TakeWritten(taken.data()));
  CHECK(taken == written);
  CHECK(!writer.TakeWritten(taken.data()));

  // Two writes before the add-on looks: the newer one.
  written[0x91] = 0x43;
  ++game->written_sequence;
  std::memcpy(game->written, written.data(), written.size());
  ++game->written_sequence;
  written[0x92] = 0x44;
  ++game->written_sequence;
  std::memcpy(game->written, written.data(), written.size());
  ++game->written_sequence;
  CHECK(writer.TakeWritten(taken.data()));
  CHECK(taken == written);

  // A game from before the seqlock counts once per write: its odd count stays until the next write. Taken once it
  // stayed for 100 ms (the add-on polls every 50 ms), not at once.
  written[0x93] = 0x45;
  std::memcpy(game->written, written.data(), written.size());
  MemoryBarrier();
  ++game->written_sequence;
  CHECK((game->written_sequence & 1) == 1);
  CHECK(!writer.TakeWritten(taken.data()));
  Sleep(60);
  CHECK(!writer.TakeWritten(taken.data()));
  Sleep(60);
  CHECK(writer.TakeWritten(taken.data()));
  CHECK(taken == written);
  CHECK(!writer.TakeWritten(taken.data()));
  written[0x94] = 0x46;  // the old game's next write: copied, then counted (even now), taken at once
  std::memcpy(game->written, written.data(), written.size());
  MemoryBarrier();
  ++game->written_sequence;
  CHECK(writer.TakeWritten(taken.data()));
  CHECK(taken == written);

  writer.Put(nullptr);
  CHECK(game->present == 0);
  CHECK(game->request == request + 2);
  CHECK((game->sequence & 1) == 0);

  UnmapViewOfFile(game);
  CloseHandle(mapping);
}

void BlockOddSequenceRepaired() {
  // A writer killed in the middle of Put left the sequence odd: the next writer makes it even again.
  HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                      sizeof(coop::input::NetworkFiguresBlock), kTestBlock);
  CHECK(mapping != nullptr);
  if (!mapping) return;
  auto* block = static_cast<coop::input::NetworkFiguresBlock*>(
      MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(coop::input::NetworkFiguresBlock)));
  CHECK(block != nullptr);
  if (block) {
    block->sequence = 7;
    {
      coop::input::NetworkFiguresWriter writer(kTestBlock);
      CHECK(writer.ok());
      CHECK((block->sequence & 1) == 0);
      // The block of an older add-on, held by a running game: no room for the guest's own lists, everything else goes on.
      coop::figures::GuestMarks marks;
      marks.favourites = {"Spyro"};
      writer.SetMarks(1, marks);
      uint32_t game = 0;
      coop::input::NetworkMarkChange change;
      CHECK(!writer.TakeAsked(&game) && !writer.TakeChange(&change));
    }
    UnmapViewOfFile(block);
  }
  CloseHandle(mapping);
}

// The guest's own lists in the block: the game asks, the add-on writes them, the game's changes come one by one.
void BlockMarks() {
  using coop::input::NetworkFiguresMarksBlock;
  constexpr wchar_t kName[] = L"Local\\SkylandersNetworkFiguresTestMarks";
  HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(NetworkFiguresMarksBlock), kName);
  CHECK(mapping != nullptr);
  if (!mapping) return;
  auto* game = static_cast<NetworkFiguresMarksBlock*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0));
  CHECK(game != nullptr);
  if (!game) {
    CloseHandle(mapping);
    return;
  }
  // From an earlier session: a question of the game that still runs, a change that was for the guest before.
  game->game = 4;
  game->asked = 1;
  game->change_sequence = 5;
  game->marks_sequence = 3;
  game->marks_game = 4;
  {
    coop::input::NetworkFiguresWriter writer(kName);
    CHECK(writer.ok());
    CHECK((game->marks_sequence & 1) == 0 && game->marks_game == 0);  // nothing of the guest before
    uint32_t asked = 0;
    CHECK(writer.TakeAsked(&asked) && asked == 4);
    CHECK(!writer.TakeAsked(&asked));
    coop::input::NetworkMarkChange change;
    CHECK(!writer.TakeChange(&change));

    coop::figures::GuestMarks marks;
    marks.favourites = {"Spyro", "Zap"};
    marks.versions = {"Spyro\tDark Spyro"};
    marks.wheel[7].figures[0] = 2;
    marks.pinned.resize(1);
    marks.pinned[0].figures[0] = 3;
    marks.recent.resize(1);
    marks.recent[0].figures[0] = 1;
    const uint32_t sequence = game->marks_sequence;
    writer.SetMarks(4, marks);
    CHECK(game->marks_sequence == sequence + 2 && game->marks_game == 4);
    CHECK(game->favourite_count == 2 && std::strcmp(game->favourites[1], "Zap") == 0);
    CHECK(game->version_count == 1 && std::strcmp(game->versions[0], "Spyro\tDark Spyro") == 0);
    CHECK(game->wheel[7].figures[0] == 2 && game->wheel[0].figures[0] == -1);
    CHECK(game->pinned_count == 1 && game->pinned[0].figures[0] == 3 && game->pinned[0].figures[1] == -1);
    CHECK(game->recent_count == 1 && game->recent[0].figures[0] == 1);

    // The game's changes, each once and in their order; more than there are places: the newest ones.
    const auto write = [&](uint32_t kind) {
      game->changes[game->change_sequence % coop::input::kMarkChanges].kind = kind;
      MemoryBarrier();
      ++game->change_sequence;
    };
    write(1);
    write(2);
    CHECK(writer.TakeChange(&change) && change.kind == 1);
    CHECK(writer.TakeChange(&change) && change.kind == 2);
    CHECK(!writer.TakeChange(&change));
    for (uint32_t i = 0; i < 40; ++i) write(100 + i);
    int taken = 0;
    while (writer.TakeChange(&change)) CHECK(change.kind == 108 + uint32_t(taken++));
    CHECK(taken == 32);

    // A new list of figures: the places in the lists were the old one's.
    writer.SetList(nullptr, 0);
    CHECK(game->marks_game == 0 && game->favourite_count == 0);
    writer.SetMarks(4, marks);
  }
  CHECK(game->marks_game == 0 && (game->marks_sequence & 1) == 0);  // gone with the guest
  UnmapViewOfFile(game);
  CloseHandle(mapping);
}

#endif  // _WIN32

void GuestFile() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("coop_figures_test_" + std::to_string(std::random_device{}()));
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);
  const fs::path file = dir / "Test Figure.dump";
  const auto original = MakeFigure(0x22, 9);
  WriteAll(file, original.data(), original.size());

  std::string error;
  coop::figures::GuestFigure figure;

  // Not a figure: the wrong size.
  const fs::path short_file = dir / "short.dump";
  WriteAll(short_file, original.data(), 1000);
  CHECK(!figure.Load(short_file, error));
  CHECK(error.find("1000") != std::string::npos);
  CHECK(!figure.Load(dir / "missing.dump", error));

  CHECK(figure.Load(file, error));
  CHECK(figure.bytes() == original);

  // The game's write: the backup keeps the original, the file gets the write.
  auto written = original;
  written[0x100] ^= 0xFF;
  CHECK(figure.Write(written.data()) == coop::figures::WriteResult::kWritten);
  const auto after = ReadAll(file);
  CHECK(after.size() == written.size() && std::memcmp(after.data(), written.data(), written.size()) == 0);
  const auto backup = ReadAll(coop::figures::BackupPath(file));
  CHECK(backup.size() == original.size() && std::memcmp(backup.data(), original.data(), original.size()) == 0);
  CHECK(!fs::exists(dir / "Test Figure.dump.coop-tmp"));

  // A second write: the backup still holds the figure from before the session.
  written[0x101] ^= 0xFF;
  CHECK(figure.Write(written.data()) == coop::figures::WriteResult::kWritten);
  const auto backup2 = ReadAll(coop::figures::BackupPath(file));
  CHECK(backup2.size() == original.size() && std::memcmp(backup2.data(), original.data(), original.size()) == 0);

  // Another figure's bytes (block 0 or 1 differ): refused, the file stays.
  auto other = written;
  other[0] ^= 0x01;
  CHECK(figure.Write(other.data()) == coop::figures::WriteResult::kOtherFigure);
  other = written;
  other[31] ^= 0x01;
  CHECK(figure.Write(other.data()) == coop::figures::WriteResult::kOtherFigure);
  const auto kept = ReadAll(file);
  CHECK(kept.size() == written.size() && std::memcmp(kept.data(), written.data(), written.size()) == 0);

  fs::remove_all(dir, ec);
}

}  // namespace

int main() {
#ifdef _WIN32
  BlockHandshake();
  BlockOddSequenceRepaired();
  BlockMarks();
#endif
  GuestFile();
  std::printf(g_failed == 0 ? "network_figures_test: all passed\n" : "network_figures_test: %d failed\n", g_failed);
  return g_failed == 0 ? 0 : 1;
}
