// The guest's own figure file: loaded once and sent to the host, then written
// again with what the host's game wrote into the figure. The file stays the only copy of the figure's progress, so
// a write-back first keeps the file as it was in <file>.before-coop (once per session; not a figure file's
// extension, so the figure library doesn't list it), then replaces the file through a temporary one.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace coop::figures {

inline constexpr size_t kFigureSize = 1024;  // 64 blocks of 16 bytes, as the figure files hold it
// Blocks 0 and 1: the tag's serial and the figure's type and variant. The games never write them, so a write-back
// that changes them is another figure, not this one's progress.
inline constexpr size_t kFixedBytes = 32;

using FigureBytes = std::array<uint8_t, kFigureSize>;

enum class WriteResult { kWritten, kOtherFigure, kBackupFailed, kWriteFailed };

class GuestFigure {
 public:
  // Reads the file: exactly kFigureSize bytes, else false and why in `error`.
  bool Load(const std::filesystem::path& path, std::string& error);
  const FigureBytes& bytes() const { return bytes_; }
  const std::filesystem::path& path() const { return path_; }

  // What the host's game wrote into the figure: the backup (first time), then the file. Never throws.
  WriteResult Write(const uint8_t* written);

 private:
  std::filesystem::path path_;
  FigureBytes bytes_{};
  bool backed_up_ = false;
};

std::filesystem::path BackupPath(const std::filesystem::path& file);

}  // namespace coop::figures
