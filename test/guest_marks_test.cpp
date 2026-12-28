// The guest's own favourites, pins and last played ones (src/figures/guest_marks.h) without a game or a connection: the three
// messages, good ones and everything a broken or a mean other side could send, and the guest's list files. Prints each failed
// check; exit code 0 when all pass.

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "figures/guest_marks.h"

namespace {

namespace fs = std::filesystem;
using namespace coop::figures;
using Message = std::vector<std::byte>;

int g_failed = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::printf("FAILED line %d: %s\n", __LINE__, #cond);             \
      ++g_failed;                                                       \
    }                                                                   \
  } while (0)

NetworkMarkEntry Entry(int a, int b = -1) {
  NetworkMarkEntry entry;
  entry.figures[0] = int16_t(a);
  entry.figures[1] = int16_t(b);
  return entry;
}

NetworkMarkChange Named(uint32_t kind, const std::string& text) {
  NetworkMarkChange change{};
  change.kind = kind;
  std::memcpy(change.text, text.data(), std::min(text.size(), sizeof change.text - 1));
  return change;
}

NetworkMarkChange Placed(uint32_t kind, int a, int b = -1) {
  NetworkMarkChange change{};
  change.kind = kind;
  change.figures = Entry(a, b);
  return change;
}

GuestMarks Some() {
  GuestMarks marks;
  marks.favourites = {"Spyro", "Chop Chop", "Sp\xC3\xBCro"};
  marks.versions = {"Spyro\tDark Spyro"};
  marks.wheel[2] = Entry(4);
  marks.pinned = {Entry(1), Entry(2, 3)};
  marks.recent = {Entry(4), Entry(0)};
  return marks;
}

void Texts() {
  CHECK(IsMarkText("Spyro", false) && IsMarkText("Spyro @ Giants\tDark Spyro [toy]", true));
  CHECK(!IsMarkText("", false) && !IsMarkText("Spyro\tDark Spyro", false) && !IsMarkText("Spyro", true));
  CHECK(!IsMarkText("\tDark Spyro", true) && !IsMarkText("Spyro\t", true) && !IsMarkText("a\tb\tc", true));
  CHECK(!IsMarkText("a/b", false) && !IsMarkText("..\\a", false) && !IsMarkText("C:a", false) && !IsMarkText("a\nb", false));
  CHECK(!IsMarkText("Spyro\xC3", false) && !IsMarkText("\x80Spyro", false));
  CHECK(IsMarkText(std::string(127, 'a'), false) && !IsMarkText(std::string(128, 'a'), false));
}

void Messages() {
  // The question.
  CHECK(ParseMarksWanted(MarksWantedMessage(4)) == 4u);
  CHECK(!ParseMarksWanted(MarksWantedMessage(0)) && !ParseMarksWanted(MarksWantedMessage(7)));
  CHECK(!ParseMarksWanted({}) && !ParseMarksWanted(Message(1, std::byte{kMarksWanted})));
  CHECK(!ParseMarksWanted(Message(3, std::byte{kMarksWanted})));

  // The lists there and back, empty ones too.
  uint32_t game = 0;
  const Message good = MarksMessage(3, Some());
  auto parsed = ParseMarks(good, 5, game);
  CHECK(parsed && *parsed == Some() && game == 3);
  parsed = ParseMarks(MarksMessage(6, {}), 0, game);
  CHECK(parsed && *parsed == GuestMarks() && game == 6);

  // A place that isn't in the guest's list of figures.
  CHECK(!ParseMarks(good, 4, game));
  for (const NetworkMarkEntry& bad : {Entry(5), Entry(-2), Entry(-1), Entry(1, 1), Entry(1, 5), Entry(1, -2), Entry(-1, 1)}) {
    GuestMarks marks;
    marks.pinned = {bad};
    CHECK(!ParseMarks(MarksMessage(3, marks), 5, game));
    marks = GuestMarks();
    marks.recent = {bad};
    CHECK(!ParseMarks(MarksMessage(3, marks), 5, game));
    if (bad == NetworkMarkEntry()) continue;  // an empty place in the wheel
    marks = GuestMarks();
    marks.wheel[7] = bad;
    CHECK(!ParseMarks(MarksMessage(3, marks), 5, game));
  }
  // Another game than the six, a text with a path in it, cut anywhere, something behind it.
  CHECK(!ParseMarks(MarksMessage(0, Some()), 5, game) && !ParseMarks(MarksMessage(7, Some()), 5, game));
  for (const char* text : {"a/b", "..\\a", "", "a\nb", "a\tb"}) {
    GuestMarks marks;
    marks.favourites = {text};
    CHECK(!ParseMarks(MarksMessage(3, marks), 5, game));
  }
  for (size_t size = 0; size < good.size(); ++size) {
    CHECK(!ParseMarks(Message(good.begin(), good.begin() + std::ptrdiff_t(size)), 5, game));
  }
  Message longer = good;
  longer.push_back(std::byte{0});
  CHECK(!ParseMarks(longer, 5, game));
  // A count past what follows, or past the limit.
  const size_t pins = 2 + 8 * 4;
  for (const int count : {3, 65, 0xFFFF}) {
    Message lies = good;
    lies[pins] = std::byte(count & 0xFF);
    lies[pins + 1] = std::byte(count >> 8);
    CHECK(!ParseMarks(lies, 5, game));
  }
  CHECK(!ParseMarks(Message(kMarksMessageMax + 1, std::byte{kMarks}), 5, game));
  CHECK(!ParseMarks(Message(67, std::byte{'L'}), 5, game));  // an older add-on's figure list

  // Long lists are cut to what one message holds, and come whole.
  GuestMarks many;
  for (int i = 0; i < 600; ++i) {
    many.favourites.push_back("n" + std::to_string(i));
    many.versions.push_back(std::string(60, 'a') + std::to_string(i) + "\t" + std::string(60, 'b'));
  }
  for (int i = 0; i < 100; ++i) many.pinned.push_back(Entry(i));
  many.recent = many.pinned;
  const Message most = MarksMessage(1, many);
  CHECK(most.size() <= kMarksMessageMax);
  parsed = ParseMarks(most, 1024, game);
  CHECK(parsed && parsed->favourites.size() == 512 && parsed->versions.size() > 300);
  CHECK(parsed && parsed->pinned.size() == 64 && parsed->recent.size() == 12);

  // One change.
  for (const NetworkMarkChange& change :
       {Named(kMarkFavourite, "Spyro"), Named(kMarkNoFavourite, "Spyro"), Named(kMarkVersion, "Spyro\tDark Spyro"),
        Placed(kMarkPlayed, 4), Placed(kMarkPinned, 0, 1), Placed(kMarkNotPinned, 2), Placed(kMarkForget, 3)}) {
    const Message message = MarkChangeMessage(change);
    const auto back = ParseMarkChange(message, 5);
    CHECK(back && back->kind == change.kind && std::memcmp(back->text, change.text, sizeof change.text) == 0);
    CHECK(back && (change.kind <= kMarkVersion || back->figures == change.figures));
    for (size_t size = 0; size < message.size(); ++size) {
      CHECK(!ParseMarkChange(Message(message.begin(), message.begin() + std::ptrdiff_t(size)), 5));
    }
    Message behind = message;
    behind.push_back(std::byte{0});
    CHECK(!ParseMarkChange(behind, 5));
  }
  CHECK(!ParseMarkChange(MarkChangeMessage(Placed(kMarkPlayed, 5)), 5) && !ParseMarkChange(MarkChangeMessage(Placed(kMarkPlayed, -1)), 5));
  CHECK(!ParseMarkChange(MarkChangeMessage(Named(kMarkFavourite, "a/b")), 5));
  CHECK(!ParseMarkChange(MarkChangeMessage(Named(kMarkVersion, "a")), 5));
  CHECK(!ParseMarkChange(MarkChangeMessage(Placed(0, 1)), 5) && !ParseMarkChange(MarkChangeMessage(Placed(8, 1)), 5));
  Message text = {std::byte{kMarkChange}, std::byte{kMarkFavourite}, std::byte{200}};
  text.resize(text.size() + 200, std::byte{'a'});
  CHECK(!ParseMarkChange(text, 5));
}

std::string FileText(const fs::path& file) {
  std::ifstream in(file);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

void Files() {
  const fs::path dir = fs::temp_directory_path() / "skylanders_coop_marks_test";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "Swap Force", ec);
  const std::vector<fs::path> figures = {dir / "Spyro.dump", dir / "Swap Force" / "Blast Zone Top.dump",
                                         dir / "Swap Force" / "Blast Zone Bottom.dump", dir / "Eruptor.dump", dir / "Zap.dump"};
  using Entries = std::vector<NetworkMarkEntry>;
  using Names = std::vector<std::string>;
  using Result = GuestMarkFiles::Result;
  GuestMarkFiles files(dir, figures);

  // Without any list there are none, and nothing is made by reading.
  CHECK(files.Read(3) == GuestMarks() && files.Read(0) == GuestMarks() && files.Read(9) == GuestMarks());
  CHECK(std::distance(fs::directory_iterator(dir), fs::directory_iterator()) == 1);

  const auto write = [&](const char* name, const char* text) { std::ofstream(dir / name) << text; };
  const fs::path favourites = dir / "portal_menu_favourites_p1.txt";
  write("portal_menu_favourites_p1.txt", "Spyro\n\nC:/secret\nChop Chop\n");
  write("portal_menu_versions_p1.txt", "Spyro\tDark Spyro\nno tab\n");
  write("portal_menu_recent_p1.txt", "Zap.dump\n");  // from before each game had its own
  write("portal_menu_recent_p1_Swap Force.txt",
        "Swap Force/Blast Zone Top.dump|swap force\\blast zone bottom.dump\nGone.dump\nSpyro.dump\nSpyro.dump\n../x.dump\n");
  write("portal_menu_pinned_p1_Swap Force.txt", "Eruptor.dump\n");
  write("portal_menu_wheel_p1.txt", "\nSpyro.dump\nGone.dump\n");
  const GuestMarks marks = files.Read(3);
  CHECK((marks.favourites == Names{"Spyro", "Chop Chop"}));  // what isn't a name stays home
  CHECK((marks.versions == Names{"Spyro\tDark Spyro"}));
  CHECK((marks.recent == Entries{Entry(1, 2), Entry(0)}));
  CHECK((marks.pinned == Entries{Entry(3)}));
  CHECK(marks.wheel[0] == NetworkMarkEntry() && marks.wheel[1] == Entry(0) && marks.wheel[2] == NetworkMarkEntry());
  CHECK((files.Read(4).recent == Entries{Entry(4)}));  // Trap Team has no list of its own yet
  uint32_t game = 0;
  CHECK(ParseMarks(MarksMessage(3, marks), figures.size(), game).has_value());

  // The changes go into the same files; lines nobody touched stay, also the ones that were never sent.
  CHECK(files.Apply(Named(kMarkFavourite, "Zap"), 3) == Result::kSaved);
  CHECK(files.Apply(Named(kMarkFavourite, "Zap"), 3) == Result::kNoChange);
  CHECK(files.Apply(Named(kMarkNoFavourite, "Spyro"), 3) == Result::kSaved);
  CHECK(files.Apply(Named(kMarkNoFavourite, "Nobody"), 3) == Result::kNoChange);
  CHECK(FileText(favourites) == "C:/secret\nChop Chop\nZap\n");
  CHECK(FileText(dir / "portal_menu_favourites_p1.txt.before-coop") == "Spyro\n\nC:/secret\nChop Chop\n");
  CHECK(files.Apply(Named(kMarkVersion, "Spyro\tLegendary Spyro"), 3) == Result::kSaved);
  CHECK(files.Apply(Named(kMarkVersion, "Zap\tLegendary Zap"), 3) == Result::kSaved);
  CHECK(FileText(dir / "portal_menu_versions_p1.txt") == "Spyro\tLegendary Spyro\nno tab\nZap\tLegendary Zap\n");
  CHECK(files.Apply(Placed(kMarkPlayed, 0), 3) == Result::kSaved);
  CHECK(files.Read(3).recent.front() == Entry(0));
  CHECK(files.Apply(Placed(kMarkPlayed, 2), 3) == Result::kSaved);  // a half elsewhere: the old pair goes
  CHECK((files.Read(3).recent == Entries{Entry(2), Entry(0)}));
  CHECK(FileText(dir / "portal_menu_recent_p1_Swap Force.txt").find("Gone.dump") != std::string::npos);
  CHECK(files.Apply(Placed(kMarkPlayed, 3), 4) == Result::kSaved);  // from the shared list into the game's own
  CHECK((files.Read(4).recent == Entries{Entry(3), Entry(4)}));
  CHECK(FileText(dir / "portal_menu_recent_p1.txt") == "Zap.dump\n");
  CHECK(files.Apply(Placed(kMarkPinned, 3), 3) == Result::kNoChange && files.Apply(Placed(kMarkPinned, 0), 3) == Result::kSaved);
  CHECK(files.Apply(Placed(kMarkNotPinned, 3), 3) == Result::kSaved);
  CHECK((files.Read(3).pinned == Entries{Entry(0)}));
  CHECK(files.Apply(Placed(kMarkForget, 0), 3) == Result::kSaved);
  CHECK(files.Read(3).pinned.empty() && (files.Read(3).recent == Entries{Entry(2)}));
  // Twelve at most, as the portal menu keeps.
  write("portal_menu_recent_p1_Giants.txt", "a\nb\nc\nd\ne\nf\ng\nh\ni\nj\nk\nl\n");
  CHECK(files.Apply(Placed(kMarkPlayed, 0), 2) == Result::kSaved);
  const std::string twelve = FileText(dir / "portal_menu_recent_p1_Giants.txt");
  CHECK(std::count(twelve.begin(), twelve.end(), '\n') == 12 && twelve.starts_with("Spyro.dump\n") && twelve.ends_with("\nk\n"));

  // What a host must not get through, whatever it sends.
  CHECK(files.Apply(Named(kMarkFavourite, "../x"), 3) == Result::kRefused && files.Apply(Placed(kMarkPlayed, 5), 3) == Result::kRefused);
  CHECK(files.Apply(Placed(kMarkPlayed, 0), 0) == Result::kRefused && files.Apply(Placed(kMarkPlayed, 0), 7) == Result::kRefused);
  CHECK(files.Apply(Placed(9, 0), 3) == Result::kRefused);
  std::string full;
  for (int i = 0; i < 1024; ++i) full += "n" + std::to_string(i) + "\n";
  write("portal_menu_favourites_p1.txt", full.c_str());
  CHECK(files.Apply(Named(kMarkFavourite, "one more"), 3) == Result::kRefused && FileText(favourites) == full);
  for (const auto& file : fs::directory_iterator(dir)) CHECK(file.path().extension() != ".coop-tmp");
  fs::remove_all(dir, ec);
}

}  // namespace

int main() {
  Texts();
  Messages();
  Files();
  if (g_failed == 0) std::printf("all guest_marks tests passed\n");
  return g_failed == 0 ? 0 : 1;
}
