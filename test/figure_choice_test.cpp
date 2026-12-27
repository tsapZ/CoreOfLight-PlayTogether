// figure_choice_test: which figure files go on the guest's list when there are too many (src/figures/figure_choice.h);
// exit code 0 when all pass.
#include "figures/figure_choice.h"

#include <cstdio>

using coop::figures::ChoiceFile;
using coop::figures::ChooseFigures;
using coop::figures::GroupOf;
using coop::figures::IsKeptCopy;

static int failed = 0;

static void Check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAILED: %s\n", what);
    ++failed;
  }
}

static int Count(const std::vector<ChoiceFile>& files, const std::vector<size_t>& keep, int group) {
  return int(std::count_if(keep.begin(), keep.end(), [&](size_t i) { return files[i].group == group; }));
}

int main() {
  // The case from the first players: one game's figures alone are more than the list holds.
  const int giants = GroupOf(105), imaginators = GroupOf(601), spyro = GroupOf(16), swap = GroupOf(3002);
  std::vector<ChoiceFile> files;
  for (int i = 0; i < 8; ++i) files.push_back({giants, i});
  for (int i = 0; i < 472; ++i) files.push_back({imaginators, 1000 + i});
  for (int i = 0; i < 11; ++i) files.push_back({spyro, i});
  for (int i = 0; i < 14; ++i) files.push_back({swap, i});
  const auto keep = ChooseFigures(files, 256);
  Check(keep.size() == 256, "the list is full");
  Check(Count(files, keep, giants) == 8 && Count(files, keep, spyro) == 11 && Count(files, keep, swap) == 14,
        "every small group is on it in full");
  Check(Count(files, keep, imaginators) == 223, "the big one fills the rest");
  Check(std::find(keep.begin(), keep.end(), size_t(8 + 471)) != keep.end(), "its newest file is on it");
  Check(std::find(keep.begin(), keep.end(), size_t(8)) == keep.end(), "its oldest is not");
  Check(std::is_sorted(keep.begin(), keep.end()), "the order of the files stays");

  const std::vector<ChoiceFile> few = {{1, 3}, {0, 1}, {1, 2}};
  Check(ChooseFigures(few, 256) == std::vector<size_t>{0, 1, 2}, "few files: all of them");
  Check(ChooseFigures({}, 256).empty(), "no files");
  Check(ChooseFigures(few, 1) == std::vector<size_t>{1}, "one place: the first group's");
  Check(IsKeptCopy("Drobot 0A1B2C3D before") && IsKeptCopy("Drobot 0A1B2C3D before (2)"), "copies of a real toy");
  Check(!IsKeptCopy("Drobot 0A1B2C3D") && !IsKeptCopy("Drobot before") && !IsKeptCopy("before") && !IsKeptCopy("") &&
            !IsKeptCopy("Drobot 0A1B2C3D (2)") && !IsKeptCopy(" ()"),
        "everything else is a figure");
  if (failed == 0) std::printf("all ok\n");
  return failed == 0 ? 0 : 1;
}
