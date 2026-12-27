// codes_layout_test: the join and reply codes stay short (2026-12-08). The host's offer and the guest's answer are
// made in this process, as the program makes them (data channels only; with video; with video and sound, the play
// mode), without a network exchange; each must fit one of the layouts in src/codes.cpp ("SKJ3." / "SKR3.", with H.265 "SKJ4." / "SKR4."), and
// what DecodeCode rebuilds must be accepted by a peer connection again. A description that fits no layout is
// printed without its session data, ready to become a layout. Exit code 0 when all pass.
#include <rtc/rtc.hpp>

#include <chrono>
#include <cstdio>
#include <future>
#include <memory>
#include <optional>
#include <sstream>
#include <string>

#include "codes.h"
#include "session_tracks.h"

namespace {

int failures = 0;

void Check(bool ok, const std::string& what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) ++failures;
}

// The lines a layout keeps (codes.cpp ParseSdp): no session data, the m= port as 9.
void PrintSkeleton(const std::string& sdp) {
  std::istringstream in(sdp);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line.rfind("o=", 0) == 0 || line.rfind("c=", 0) == 0 || line.rfind("a=setup:", 0) == 0 ||
        line.rfind("a=ice-ufrag:", 0) == 0 || line.rfind("a=ice-pwd:", 0) == 0 ||
        line.rfind("a=fingerprint:", 0) == 0 || line.rfind("a=candidate:", 0) == 0 || line == "a=end-of-candidates") {
      continue;
    }
    if (line.rfind("m=", 0) == 0) {
      const size_t a = line.find(' '), b = line.find(' ', a + 1);
      line = line.substr(0, a) + " 9" + line.substr(b);
    }
    std::printf("      \"%s\",\n", line.c_str());
  }
}

// Waits for the connection's candidates (host ones only: no STUN server here), then returns its description.
std::optional<std::string> Gathered(const std::shared_ptr<rtc::PeerConnection>& pc,
                                    std::shared_ptr<std::promise<void>> done) {
  if (done->get_future().wait_for(std::chrono::seconds(10)) != std::future_status::ready) return std::nullopt;
  const auto description = pc->localDescription();
  if (!description) return std::nullopt;
  return std::string(*description);
}

std::shared_ptr<rtc::PeerConnection> NewPeer(std::shared_ptr<std::promise<void>>& done) {
  auto pc = std::make_shared<rtc::PeerConnection>(rtc::Configuration());
  done = std::make_shared<std::promise<void>>();
  auto set = std::make_shared<bool>(false);
  pc->onGatheringStateChange([done, set](rtc::PeerConnection::GatheringState state) {
    if (state == rtc::PeerConnection::GatheringState::Complete && !*set) {
      *set = true;
      done->set_value();
    }
  });
  return pc;
}

// hevc: 0 the host offers H.264 only; 1 H.265 too and the guest keeps it; 2 H.265 too and the guest keeps H.264
// (no decoder). The guest holds its tracks as coop_probe does (one nobody holds is answered as rejected).
void Case(const char* name, bool video, bool audio, int hevc = 0) {
  std::shared_ptr<std::promise<void>> host_done, guest_done;
  auto host = NewPeer(host_done);
  std::shared_ptr<rtc::Track> video_track, audio_track;
  if (video) video_track = host->addTrack(coop::HostVideoDescription(hevc != 0));
  if (audio) audio_track = host->addTrack(coop::HostAudioDescription());
  auto control = host->createDataChannel("control");
  const auto offer = Gathered(host, host_done);
  Check(offer.has_value(), std::string(name) + ": the host's offer");
  if (!offer) return;

  auto guest = NewPeer(guest_done);
  std::vector<std::shared_ptr<rtc::Track>> guest_tracks;
  guest->onTrack([&](std::shared_ptr<rtc::Track> track) {
    if (track->mid() == "video") {
      auto description = track->description();
      coop::KeepOneVideoCodec(description, hevc == 1);
      track->setDescription(std::move(description));
    }
    guest_tracks.push_back(track);
  });
  guest->setRemoteDescription(rtc::Description(*offer, rtc::Description::Type::Offer));
  const auto answer = Gathered(guest, guest_done);
  Check(answer.has_value(), std::string(name) + ": the guest's answer");
  if (!answer) return;

  const std::string join = coop::EncodeCode(coop::CodeKind::kJoin, *offer);
  const std::string reply = coop::EncodeCode(coop::CodeKind::kReply, *answer);
  // Short codes are version 3 for H.264 (an older add-on reads them) and version 4 once H.265 is in them.
  const std::string join_prefix = hevc != 0 ? "SKJ4." : "SKJ3.";
  const std::string reply_prefix = hevc == 1 ? "SKR4." : "SKR3.";
  Check(join.rfind(join_prefix, 0) == 0,
        std::string(name) + ": join code short, " + join_prefix + " (" + std::to_string(join.size()) + ")");
  if (join.rfind("SKJ", 0) == 0 && join.size() > 300) PrintSkeleton(*offer);
  Check(reply.rfind(reply_prefix, 0) == 0,
        std::string(name) + ": reply code short, " + reply_prefix + " (" + std::to_string(reply.size()) + ")");
  if (reply.rfind("SKR", 0) == 0 && reply.size() > 300) PrintSkeleton(*answer);

  // What a friend's program rebuilds from the codes must still be a description libdatachannel takes.
  const auto offer_back = coop::DecodeCode(coop::CodeKind::kJoin, join);
  const auto answer_back = coop::DecodeCode(coop::CodeKind::kReply, reply);
  Check(offer_back.has_value() && answer_back.has_value(), std::string(name) + ": both codes decode");
  if (!offer_back || !answer_back) return;
  bool taken = true;
  try {
    std::shared_ptr<std::promise<void>> other_done;
    auto other = NewPeer(other_done);
    other->setRemoteDescription(rtc::Description(*offer_back, rtc::Description::Type::Offer));
    host->setRemoteDescription(rtc::Description(*answer_back, rtc::Description::Type::Answer));
  } catch (const std::exception& e) {
    std::printf("     %s\n", e.what());
    taken = false;
  }
  Check(taken, std::string(name) + ": the rebuilt descriptions are accepted");
}

}  // namespace

int main() {
  rtc::InitLogger(rtc::LogLevel::None);  // the in-process peers try to connect; their handshake noise is no result
  Case("data channels", false, false);
  Case("video", true, false);
  Case("video and sound", true, true);
  Case("video, H.265 taken", true, false, 1);
  Case("video, H.265 refused", true, false, 2);
  Case("video and sound, H.265 taken", true, true, 1);
  Case("video and sound, H.265 refused", true, true, 2);
  const std::string mark = "\xEF\xBB\xBF";
  Check(coop::IsNewerCode("SKJ7.abc") && coop::IsNewerCode(" " + mark + "SKR5.abc"), "a newer add-on's code is known");
  Check(!coop::IsNewerCode("SKJ4.abc") && !coop::IsNewerCode(mark + "SKJ3.abc") && !coop::IsNewerCode(mark + "hello") &&
            !coop::IsNewerCode(mark),
        "a code of today, other text and nothing are not newer");
  std::printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
