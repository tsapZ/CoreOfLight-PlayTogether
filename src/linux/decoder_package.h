// Which package brings an H.264 decoder on this Linux, from the text of /etc/os-release. Header only, for the test.
#pragma once

#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>

namespace coop {

// "SteamOS" there: its system comes with FFmpeg and is read-only, so there is nothing to install. Core of Light has a
// sentence of its own for that word (its src/coop_ui.cpp).
inline std::string DecoderPackage(const std::string& os_release) {
  // ID=ubuntu, ID_LIKE="rhel fedora": the names of the system and of those it is made from.
  std::string ids = " ";
  std::istringstream lines(os_release);
  for (std::string line; std::getline(lines, line);) {
    if (line.rfind("ID=", 0) != 0 && line.rfind("ID_LIKE=", 0) != 0) continue;
    if (line.rfind("ID=steamos", 0) == 0 || line.rfind("ID=\"steamos\"", 0) == 0) return "SteamOS";
    for (const char c : line.substr(line.find('=') + 1)) {
      if (c != '"' && c != '\'' && c != '\r') ids += c;
    }
    ids += ' ';
  }
  const auto any = [&](std::initializer_list<std::string_view> names) {
    for (const std::string_view name : names) {
      if (ids.find(" " + std::string(name) + " ") != std::string::npos) return true;
    }
    return false;
  };
  // Fedora's own ffmpeg-free has no H.264; this one goes beside it.
  if (any({"fedora", "rhel", "centos"})) return "libavcodec-freeworld (RPM Fusion)";
  if (any({"opensuse", "suse"})) return "ffmpeg (Packman)";
  return "ffmpeg";  // Debian, Ubuntu, Arch and most others
}

}  // namespace coop
