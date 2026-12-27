// The host's media tracks as the session describes them: one place for the program (src/probe/main.cpp) and the
// code layout test (test/codes_layout_test.cpp), so a change here shows up in the test before it makes the join
// and reply codes long again (kLayouts in codes.cpp lists the descriptions these produce).
#pragma once

#include <rtc/rtc.hpp>

#include <cstdint>

namespace coop {

constexpr uint32_t kVideoSsrc = 0x5C0A0001;
constexpr uint32_t kAudioSsrc = 0x5C0A0002;
constexpr int kVideoPayloadType = 96;
constexpr int kVideoPayloadTypeH265 = 97;
constexpr int kAudioPayloadType = 111;

// hevc: H.265 offered next to H.264 (the host's card encodes it); the guest's answer keeps one (KeepOneVideoCodec).
inline rtc::Description::Video HostVideoDescription(bool hevc = false) {
  rtc::Description::Video media("video", rtc::Description::Direction::SendOnly);
  if (hevc) media.addH265Codec(kVideoPayloadTypeH265);
  media.addH264Codec(kVideoPayloadType);
  media.addSSRC(kVideoSsrc, "coop");
  return media;
}

// Whether a picture media section has H.265 among its codecs.
inline bool HasH265(const rtc::Description::Media& media) {
  for (int pt : media.payloadTypes()) {
    const auto* map = media.rtpMap(pt);
    if (map && map->format == "H265") return true;
  }
  return false;
}

// The guest's answer keeps one picture codec: H.265 when the host offered it and the guest can decode it, else
// H.264. True for H.265.
inline bool KeepOneVideoCodec(rtc::Description::Media& media, bool can_hevc) {
  const bool hevc = can_hevc && HasH265(media);
  media.removeFormat(hevc ? "H264" : "H265");
  return hevc;
}

// The host: whether the guest's answer (SDP) took H.265 for the picture.
inline bool AnswerTakesH265(const std::string& sdp) {
  rtc::Description description(sdp, rtc::Description::Type::Answer);
  for (int i = 0; i < description.mediaCount(); ++i) {
    auto media = description.media(i);
    if (!std::holds_alternative<rtc::Description::Media*>(media)) continue;
    const auto* m = std::get<rtc::Description::Media*>(media);
    if (m->mid() == "video") return HasH265(*m);
  }
  return false;
}

inline rtc::Description::Audio HostAudioDescription() {
  rtc::Description::Audio media("audio", rtc::Description::Direction::SendOnly);
  media.addOpusCodec(kAudioPayloadType);
  media.addSSRC(kAudioSsrc, "coop");
  return media;
}

}  // namespace coop
