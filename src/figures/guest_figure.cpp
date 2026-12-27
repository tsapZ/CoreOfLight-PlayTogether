// The guest's own figure file (guest_figure.h).

#include "figures/guest_figure.h"

#include <cstring>
#include <fstream>
#include <system_error>

namespace coop::figures {

namespace {

bool WriteWhole(const std::filesystem::path& path, const uint8_t* data, size_t size) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
  out.flush();
  return static_cast<bool>(out);
}

}  // namespace

std::filesystem::path BackupPath(const std::filesystem::path& file) {
  std::filesystem::path backup = file;
  backup += ".before-coop";
  return backup;
}

bool GuestFigure::Load(const std::filesystem::path& path, std::string& error) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec) {
    error = "can't read the figure file";
    return false;
  }
  if (size != kFigureSize) {
    error = "not a figure file (" + std::to_string(size) + " bytes, a figure has " + std::to_string(kFigureSize) + ")";
    return false;
  }
  std::ifstream in(path, std::ios::binary);
  FigureBytes bytes{};
  if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
    error = "can't read the figure file";
    return false;
  }
  path_ = path;
  bytes_ = bytes;
  backed_up_ = false;
  return true;
}

WriteResult GuestFigure::Write(const uint8_t* written) {
  if (std::memcmp(written, bytes_.data(), kFixedBytes) != 0) return WriteResult::kOtherFigure;
  std::error_code ec;
  if (!backed_up_) {
    std::filesystem::copy_file(path_, BackupPath(path_), std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) return WriteResult::kBackupFailed;
    backed_up_ = true;
  }
  // Through a temporary file next to it: a crash in the middle leaves the old file whole.
  std::filesystem::path temp = path_;
  temp += ".coop-tmp";
  if (!WriteWhole(temp, written, kFigureSize)) {
    std::filesystem::remove(temp, ec);
    return WriteResult::kWriteFailed;
  }
  std::filesystem::rename(temp, path_, ec);
  if (ec) {
    std::filesystem::remove(temp, ec);
    return WriteResult::kWriteFailed;
  }
  std::memcpy(bytes_.data(), written, kFigureSize);
  return WriteResult::kWritten;
}

}  // namespace coop::figures
