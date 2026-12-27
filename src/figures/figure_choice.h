// Which of the guest's figure files go on the list for the host's game when there are more than fit. By file name alone
// (before 2026-12-22) 472 Imaginators files filled the 256 places, and none of the folders after them in the alphabet
// (Spyro's Adventure, Swap Force, ...) was on it: in those games the guest saw only the host's figures.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <string_view>
#include <vector>

namespace coop::figures {

// Whether a file name (without its extension) is a copy the games made of a real toy's older state: "<name> <the toy's
// serial, 8 hex digits> before", maybe with " (2)" (skylanders-portal, RealPortalBridge::Finish). Not a figure to play.
inline bool IsKeptCopy(std::string_view stem) {
  if (const size_t open = stem.rfind(" ("); open != stem.npos && stem.ends_with(')') && open + 3 < stem.size() &&
      stem.substr(open + 2, stem.size() - open - 3).find_first_not_of("0123456789") == stem.npos) {
    stem = stem.substr(0, open);
  }
  constexpr std::string_view kEnd = " before";
  if (!stem.ends_with(kEnd) || stem.size() < kEnd.size() + 9) return false;
  stem.remove_suffix(kEnd.size());
  return stem[stem.size() - 9] == ' ' && stem.substr(stem.size() - 8).find_first_not_of("0123456789ABCDEF") == stem.npos;
}

// The figures' numbers go by game and kind in hundreds (0-32 Spyro's Adventure, 100-115 Giants, 200s magic items, ...).
// By number and not by folder: some players have all files in one.
inline int GroupOf(uint16_t id) { return id / 100; }

struct ChoiceFile {
  int group = 0;         // GroupOf the figure
  int64_t written = 0;   // when the file was last written, any clock: the figures played lately are the newest
};

// The places in `files` to keep, at most `most`, in the order of `files`: all of them when they fit, else one from
// each group in turn, each group's newest first.
inline std::vector<size_t> ChooseFigures(const std::vector<ChoiceFile>& files, size_t most) {
  std::vector<size_t> keep;
  if (files.size() <= most) {
    for (size_t i = 0; i < files.size(); ++i) keep.push_back(i);
    return keep;
  }
  std::map<int, std::vector<size_t>> groups;
  for (size_t i = 0; i < files.size(); ++i) groups[files[i].group].push_back(i);
  for (auto& [name, group] : groups) {
    std::stable_sort(group.begin(), group.end(),
                     [&files](size_t a, size_t b) { return files[a].written > files[b].written; });
  }
  for (size_t round = 0; keep.size() < most; ++round) {
    for (const auto& [name, group] : groups) {
      if (round < group.size() && keep.size() < most) keep.push_back(group[round]);
    }
  }
  std::sort(keep.begin(), keep.end());
  return keep;
}

}  // namespace coop::figures
