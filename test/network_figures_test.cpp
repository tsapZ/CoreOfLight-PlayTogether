// The guest figures without a game or a connection: the host's block handshake against a
// stand-in game side, and the guest's file write-back. Prints each failed check; exit code 0 when all pass.

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <windows.h>

#include "figures/guest_figure.h"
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

constexpr wchar_t kTestBlock[] = L"Local\\SkylandersNetworkFiguresTest";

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
    }
    UnmapViewOfFile(block);
  }
  CloseHandle(mapping);
}

void GuestFile() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("coop_figures_test_" + std::to_string(GetCurrentProcessId()));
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
  BlockHandshake();
  BlockOddSequenceRepaired();
  GuestFile();
  std::printf(g_failed == 0 ? "network_figures_test: all passed\n" : "network_figures_test: %d failed\n", g_failed);
  return g_failed == 0 ? 0 : 1;
}
