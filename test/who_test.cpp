// who_test: the players' names and pictures (src/who.h). Exit code 0 when all pass.
#include "who.h"

#include <cstdio>
#include <string>

namespace {

int failures = 0;

void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failures;
}

}  // namespace

int main() {
  using namespace coop;
  // What is a name.
  Check(CleanName("Robin") == "Robin", "a plain name");
  Check(CleanName("J\xC3\xB6rg \xE2\x98\x86 \xF0\x9F\x90\x89") == "J\xC3\xB6rg \xE2\x98\x86 \xF0\x9F\x90\x89",
        "an umlaut, a star, a dragon");
  Check(CleanName("").empty(), "no name");
  Check(CleanName("a\nENDED connection closed").empty(), "a line break");
  Check(CleanName(std::string("a\0b", 3)).empty(), "a zero byte");
  Check(CleanName("\xC2\x85").empty(), "a C1 control character");
  Check(CleanName("abc\xE2\x80\xAE" "def").empty(), "a direction override");
  Check(CleanName("\xE2\x80\xA8").empty(), "a line separator");
  Check(CleanName("\xC0\x8A").empty(), "an overlong line break");
  Check(CleanName("\xED\xA0\x80").empty(), "a surrogate");
  Check(CleanName("\xE2\x98").empty(), "a cut character");
  Check(CleanName("\xFF").empty(), "no UTF-8 at all");
  Check(CleanName(std::string(kWhoNameMax, 'x')).size() == kWhoNameMax, "the longest name");
  Check(CleanName(std::string(kWhoNameMax + 1, 'x')).empty(), "one byte too long");

  // The launcher's option.
  const auto me = ParseWhoOption("460,4352,526f62696e");
  Check(me && me->id == 460 && me->variant == 4352 && me->name == "Robin", "the option");
  const auto nameless = ParseWhoOption("0,0,");
  Check(nameless && nameless->id == 0 && nameless->name.empty(), "the option without a name");
  const auto faceless = ParseWhoOption("65535,65535,");
  Check(faceless && faceless->id == kNoPicture && faceless->variant == kNoPicture, "the option without a picture");
  Check(!ParseWhoOption("") && !ParseWhoOption("1,2") && !ParseWhoOption("1,,00") && !ParseWhoOption("65536,0,"),
        "broken options");
  Check(!ParseWhoOption("1,2,5") && !ParseWhoOption("1,2,zz") && !ParseWhoOption("-1,2,"), "broken hex and signs");

  // Over the line and into the launcher's line.
  const auto there = ParseWhoMessage(WhoMessage(*me));
  Check(there && there->id == 460 && there->variant == 4352 && there->name == "Robin", "the message and back");
  Check(there && WhoLine(*there) == "PEER 460 4352 526f62696e", "the launcher's line");
  auto bad = WhoMessage(*me);
  bad[6] = std::byte{'\n'};
  const auto cleaned = ParseWhoMessage(bad);
  Check(cleaned && cleaned->name.empty() && WhoLine(*cleaned) == "PEER 460 4352 ", "a line break from the other side");
  Check(!ParseWhoMessage(std::vector<std::byte>(4, std::byte{kWho})), "a short message");
  Check(!ParseWhoMessage(std::vector<std::byte>(6 + kWhoNameMax, std::byte{kWho})), "a long message");
  Check(!ParseWhoMessage({}), "an empty message");

  std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
