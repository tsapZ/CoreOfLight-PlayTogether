// session_messages_test: the structs that go over the data channels (src/session_messages.h) against the bytes they
// have to be, written out by hand, so a Windows and a Linux add-on understand each other. The bytes between the fields
// say nothing and aren't compared. Exit code 0 when all pass.
#include "session_messages.h"

#include <cstdio>
#include <vector>

using namespace coop::messages;

namespace {

int failed = 0;
constexpr int kAny = -1;  // a byte between two fields

void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failed;
}

bool Same(const std::vector<std::byte>& data, const std::vector<int>& bytes) {
  if (data.size() != bytes.size()) return false;
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (bytes[i] != kAny && std::to_integer<int>(data[i]) != bytes[i]) return false;
  }
  return true;
}

std::vector<std::byte> Bytes(const std::vector<int>& bytes) {
  std::vector<std::byte> data;
  for (const int b : bytes) data.push_back(std::byte(b == kAny ? 0xEE : b));
  return data;
}

}  // namespace

int main() {
  coop::input::PadState state;
  state.buttons = 0x1020;
  state.left_trigger = 7;
  state.right_trigger = 255;
  state.lx = -32768;
  state.ly = 32767;
  state.rx = 258;
  state.ry = -1;
  const std::vector<int> pad = {'X',  kAny, kAny, kAny, 0x04, 0x03, 0x02, 0x01, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01,
                                0x20, 0x10, 7,    255,  0x00, 0x80, 0xFF, 0x7F, 0x02, 0x01, 0xFF, 0xFF, kAny, kAny, kAny, kAny};
  Check(Same(Pack(PadMessage{kPad, 0x01020304, 0x0102030405060708, state}), pad), "the pad's message");
  PadMessage got;
  Check(Unpack(Bytes(pad), got) && got.kind == kPad && got.seq == 0x01020304 && got.sent_us == 0x0102030405060708 &&
            got.state == state,
        "and read back");

  Check(Same(Pack(SoundHeard{kSoundHeard, 0x01020304}), {'S', kAny, kAny, kAny, 4, 3, 2, 1}), "a sound frame was heard");
  Check(Same(Pack(Ping{kPing, 5, -2}), {'P', kAny, kAny, kAny, 5, 0, 0, 0, 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}),
        "the ping");
  Check(Same(Pack(LineRtt{kLineRtt, 0x1234}), {'T', kAny, kAny, kAny, 0x34, 0x12, 0, 0}), "the line's round trip");

  const std::vector<int> shown = {'F',  kAny, kAny, kAny, 1, 0, 0, 0, 2, 0, 0, 0, kAny, kAny, kAny, kAny, 3, 0, 0, 0,
                                  0,    0,    0,    0,    4, 0, 0, 0, 0, 0, 0, 0, 5,    0,    0,    0,    0, 0, 0, 0};
  Check(Same(Pack(FrameShown{kFrameShown, 1, 2, 3, 4, 5}), shown), "a picture was shown");
  // A guest from before the last field: 32 bytes.
  FrameShown old;
  auto shorter = Bytes(shown);
  shorter.resize(32);
  Check(UnpackGrown(shorter, old, offsetof(FrameShown, first_us)) && old.decode_start_us == 4 && old.first_us == 0,
        "the older, shorter one");
  shorter.resize(31);
  Check(!UnpackGrown(shorter, old, offsetof(FrameShown, first_us)), "one that is too short is refused");

  std::printf("%d failed\n", failed);
  return failed ? 1 : 0;
}
