#include "codes.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif

namespace coop {
namespace {

constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

std::string Prefix(CodeKind kind, int version) {
  return std::string("SK") + (kind == CodeKind::kJoin ? 'J' : 'R') + char('0' + version) + '.';
}

std::string Base64UrlEncode(const std::string& in) {
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    const uint32_t v = (uint8_t(in[i]) << 16) | (uint8_t(in[i + 1]) << 8) | uint8_t(in[i + 2]);
    out += kAlphabet[(v >> 18) & 63];
    out += kAlphabet[(v >> 12) & 63];
    out += kAlphabet[(v >> 6) & 63];
    out += kAlphabet[v & 63];
  }
  if (i + 1 == in.size()) {
    const uint32_t v = uint8_t(in[i]) << 16;
    out += kAlphabet[(v >> 18) & 63];
    out += kAlphabet[(v >> 12) & 63];
  } else if (i + 2 == in.size()) {
    const uint32_t v = (uint8_t(in[i]) << 16) | (uint8_t(in[i + 1]) << 8);
    out += kAlphabet[(v >> 18) & 63];
    out += kAlphabet[(v >> 12) & 63];
    out += kAlphabet[(v >> 6) & 63];
  }
  return out;
}

std::optional<std::string> Base64UrlDecode(const std::string& in) {
  std::array<int, 256> value{};
  value.fill(-1);
  for (int i = 0; i < 64; ++i) value[uint8_t(kAlphabet[i])] = i;
  std::string out;
  uint32_t bits = 0;
  int count = 0;
  for (const char c : in) {
    if (c == ' ' || c == '\r' || c == '\n' || c == '\t') continue;
    const int v = value[uint8_t(c)];
    if (v < 0) return std::nullopt;
    bits = (bits << 6) | uint32_t(v);
    count += 6;
    if (count >= 8) {
      count -= 8;
      out += char((bits >> count) & 0xFF);
    }
  }
  return out;
}

// --- The compact form -------------------------------------------------------------------------
//
// An SDP is split into its skeleton (every line that is the same in each session of this program)
// and the session data (ICE user name and password, DTLS fingerprint, setup role, candidates). The
// skeleton must be one of kLayouts; the code then carries the layout's number and the session data.
// A skeleton outside the table (another libdatachannel version, a new track) goes out as the whole
// SDP instead, so a mismatch costs code length, never a broken connection.

// The layouts this program produces, as libdatachannel v0.24.8 writes them (ports as 9; the media
// sections' c= lines and all session data left out). The video SSRC is kVideoSsrc (0x5C0A0001).
const std::vector<std::vector<const char*>> kLayouts = {
    // 0: data channels only (coop_probe without --video), offer and answer alike.
    {"v=0", "s=-", "t=0 0", "a=group:BUNDLE 0", "a=msid-semantic:WMS *", "a=ice-options:ice2 trickle",
     "m=application 9 UDP/DTLS/SCTP webrtc-datachannel", "a=mid:0", "a=sendrecv", "a=sctp-port:5000",
     "a=max-message-size:262144"},
    // 1: the host's offer with the video track.
    {"v=0", "s=-", "t=0 0", "a=group:BUNDLE video 0", "a=group:LS video", "a=msid-semantic:WMS *",
     "a=ice-options:ice2 trickle", "m=video 9 UDP/TLS/RTP/SAVPF 96", "a=mid:video", "a=sendonly",
     "a=ssrc:1544159233 cname:coop", "a=rtcp-mux", "a=rtpmap:96 H264/90000", "a=rtcp-fb:96 nack",
     "a=rtcp-fb:96 nack pli", "a=rtcp-fb:96 goog-remb",
     "a=fmtp:96 profile-level-id=42e01f;packetization-mode=1;level-asymmetry-allowed=1",
     "m=application 9 UDP/DTLS/SCTP webrtc-datachannel", "a=mid:0", "a=sendrecv", "a=sctp-port:5000",
     "a=max-message-size:262144"},
    // 2: the guest's answer to 1.
    {"v=0", "s=-", "t=0 0", "a=group:BUNDLE video 0", "a=group:LS video", "a=msid-semantic:WMS *",
     "a=ice-options:ice2 trickle", "m=video 9 UDP/TLS/RTP/SAVPF 96", "a=mid:video", "a=recvonly", "a=rtcp-mux",
     "a=rtpmap:96 H264/90000", "a=rtcp-fb:96 nack", "a=rtcp-fb:96 nack pli", "a=rtcp-fb:96 goog-remb",
     "a=fmtp:96 profile-level-id=42e01f;packetization-mode=1;level-asymmetry-allowed=1",
     "m=application 9 UDP/DTLS/SCTP webrtc-datachannel", "a=mid:0", "a=sendrecv", "a=sctp-port:5000",
     "a=max-message-size:262144"},
    // 3: the host's offer with video and sound (skylanders_coop --play). Missing until 2026-12-08: every play code
    // went out whole, about 1850 characters instead of about 120 (the first test with two PCs).
    // test/codes_layout_test.cpp checks 3 and 4 against libdatachannel's real descriptions.
    {"v=0", "s=-", "t=0 0", "a=group:BUNDLE video audio 0", "a=group:LS video audio", "a=msid-semantic:WMS *",
     "a=ice-options:ice2 trickle", "m=video 9 UDP/TLS/RTP/SAVPF 96", "a=mid:video", "a=sendonly",
     "a=ssrc:1544159233 cname:coop", "a=rtcp-mux", "a=rtpmap:96 H264/90000", "a=rtcp-fb:96 nack",
     "a=rtcp-fb:96 nack pli", "a=rtcp-fb:96 goog-remb",
     "a=fmtp:96 profile-level-id=42e01f;packetization-mode=1;level-asymmetry-allowed=1",
     "m=audio 9 UDP/TLS/RTP/SAVPF 111", "a=mid:audio", "a=sendonly", "a=ssrc:1544159234 cname:coop", "a=rtcp-mux",
     "a=rtpmap:111 opus/48000/2", "a=fmtp:111 minptime=10;maxaveragebitrate=96000;stereo=1;sprop-stereo=1;useinbandfec=1",
     "m=application 9 UDP/DTLS/SCTP webrtc-datachannel", "a=mid:0", "a=sendrecv", "a=sctp-port:5000",
     "a=max-message-size:262144"},
    // 4: the guest's answer to 3.
    {"v=0", "s=-", "t=0 0", "a=group:BUNDLE video audio 0", "a=group:LS video audio", "a=msid-semantic:WMS *",
     "a=ice-options:ice2 trickle", "m=video 9 UDP/TLS/RTP/SAVPF 96", "a=mid:video", "a=recvonly", "a=rtcp-mux",
     "a=rtpmap:96 H264/90000", "a=rtcp-fb:96 nack", "a=rtcp-fb:96 nack pli", "a=rtcp-fb:96 goog-remb",
     "a=fmtp:96 profile-level-id=42e01f;packetization-mode=1;level-asymmetry-allowed=1",
     "m=audio 9 UDP/TLS/RTP/SAVPF 111", "a=mid:audio", "a=recvonly", "a=rtcp-mux", "a=rtpmap:111 opus/48000/2",
     "a=fmtp:111 minptime=10;maxaveragebitrate=96000;stereo=1;sprop-stereo=1;useinbandfec=1",
     "m=application 9 UDP/DTLS/SCTP webrtc-datachannel", "a=mid:0", "a=sendrecv", "a=sctp-port:5000",
     "a=max-message-size:262144"},
    // 5-8 (2026-12-14, kFirstHevcLayout): the host's offer with H.265 next to H.264 (its card encodes HEVC), the guest's answer that
    // took H.265; an answer that kept H.264 is 2 or 4. 5: offer, video; 6: answer to 5; 7: offer, video and sound;
    // 8: answer to 7. test/codes_layout_test.cpp checks them against libdatachannel's real descriptions.
    {"v=0", "s=-", "t=0 0", "a=group:BUNDLE video 0", "a=group:LS video", "a=msid-semantic:WMS *",
     "a=ice-options:ice2 trickle", "m=video 9 UDP/TLS/RTP/SAVPF 97 96", "a=mid:video", "a=sendonly",
     "a=ssrc:1544159233 cname:coop", "a=rtcp-mux", "a=rtpmap:96 H264/90000", "a=rtcp-fb:96 nack",
     "a=rtcp-fb:96 nack pli", "a=rtcp-fb:96 goog-remb",
     "a=fmtp:96 profile-level-id=42e01f;packetization-mode=1;level-asymmetry-allowed=1",
     "a=rtpmap:97 H265/90000", "a=rtcp-fb:97 nack", "a=rtcp-fb:97 nack pli", "a=rtcp-fb:97 goog-remb",
     "m=application 9 UDP/DTLS/SCTP webrtc-datachannel", "a=mid:0", "a=sendrecv", "a=sctp-port:5000",
     "a=max-message-size:262144"},
    {"v=0", "s=-", "t=0 0", "a=group:BUNDLE video 0", "a=group:LS video", "a=msid-semantic:WMS *",
     "a=ice-options:ice2 trickle", "m=video 9 UDP/TLS/RTP/SAVPF 97", "a=mid:video", "a=recvonly", "a=rtcp-mux",
     "a=rtpmap:97 H265/90000", "a=rtcp-fb:97 nack", "a=rtcp-fb:97 nack pli", "a=rtcp-fb:97 goog-remb",
     "m=application 9 UDP/DTLS/SCTP webrtc-datachannel", "a=mid:0", "a=sendrecv", "a=sctp-port:5000",
     "a=max-message-size:262144"},
    {"v=0", "s=-", "t=0 0", "a=group:BUNDLE video audio 0", "a=group:LS video audio", "a=msid-semantic:WMS *",
     "a=ice-options:ice2 trickle", "m=video 9 UDP/TLS/RTP/SAVPF 97 96", "a=mid:video", "a=sendonly",
     "a=ssrc:1544159233 cname:coop", "a=rtcp-mux", "a=rtpmap:96 H264/90000", "a=rtcp-fb:96 nack",
     "a=rtcp-fb:96 nack pli", "a=rtcp-fb:96 goog-remb",
     "a=fmtp:96 profile-level-id=42e01f;packetization-mode=1;level-asymmetry-allowed=1",
     "a=rtpmap:97 H265/90000", "a=rtcp-fb:97 nack", "a=rtcp-fb:97 nack pli", "a=rtcp-fb:97 goog-remb",
     "m=audio 9 UDP/TLS/RTP/SAVPF 111", "a=mid:audio", "a=sendonly", "a=ssrc:1544159234 cname:coop", "a=rtcp-mux",
     "a=rtpmap:111 opus/48000/2", "a=fmtp:111 minptime=10;maxaveragebitrate=96000;stereo=1;sprop-stereo=1;useinbandfec=1",
     "m=application 9 UDP/DTLS/SCTP webrtc-datachannel", "a=mid:0", "a=sendrecv", "a=sctp-port:5000",
     "a=max-message-size:262144"},
    {"v=0", "s=-", "t=0 0", "a=group:BUNDLE video audio 0", "a=group:LS video audio", "a=msid-semantic:WMS *",
     "a=ice-options:ice2 trickle", "m=video 9 UDP/TLS/RTP/SAVPF 97", "a=mid:video", "a=recvonly", "a=rtcp-mux",
     "a=rtpmap:97 H265/90000", "a=rtcp-fb:97 nack", "a=rtcp-fb:97 nack pli", "a=rtcp-fb:97 goog-remb",
     "m=audio 9 UDP/TLS/RTP/SAVPF 111", "a=mid:audio", "a=recvonly", "a=rtcp-mux", "a=rtpmap:111 opus/48000/2",
     "a=fmtp:111 minptime=10;maxaveragebitrate=96000;stereo=1;sprop-stereo=1;useinbandfec=1",
     "m=application 9 UDP/DTLS/SCTP webrtc-datachannel", "a=mid:0", "a=sendrecv", "a=sctp-port:5000",
     "a=max-message-size:262144"},
};

constexpr uint8_t kFirstHevcLayout = 5;  // the layouts from here on go out as version 4

enum CandidateType : uint8_t { kHost = 0, kSrflx = 1, kPrflx = 2, kRelay = 3 };
constexpr const char* kTypeNames[] = {"host", "srflx", "prflx", "relay"};
constexpr const char* kSetups[] = {"actpass", "active", "passive"};

struct Candidate {
  uint8_t type = kHost;
  bool v6 = false;
  std::array<uint8_t, 16> addr{};
  uint16_t port = 0;
};

struct Parts {
  uint8_t layout = 0;
  uint8_t setup = 0;
  std::string ufrag, pwd;
  std::array<uint8_t, 32> fingerprint{};
  std::vector<Candidate> candidates;
};

bool StartsWith(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

int HexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool ParseCandidate(const std::string& value, Candidate& out) {
  // <foundation> <component> <transport> <priority> <address> <port> typ <type> [...]
  std::istringstream in(value);
  std::string foundation, component, transport, priority, address, typ, type;
  unsigned port = 0;
  if (!(in >> foundation >> component >> transport >> priority >> address >> port >> typ >> type)) return false;
  if (component != "1" || (transport != "UDP" && transport != "udp") || typ != "typ" || port > 65535) return false;
  bool known = false;
  for (uint8_t t = 0; t < 4; ++t) {
    if (type == kTypeNames[t]) {
      out.type = t;
      known = true;
    }
  }
  if (!known) return false;
  if (inet_pton(AF_INET, address.c_str(), out.addr.data()) == 1) {
    out.v6 = false;
  } else if (inet_pton(AF_INET6, address.c_str(), out.addr.data()) == 1) {
    out.v6 = true;
  } else {
    return false;  // a host name (mDNS) or junk
  }
  out.port = uint16_t(port);
  return true;
}

// The session data of one SDP and its skeleton's layout number; nullopt when the session data is
// inconsistent (two ICE passwords, ...) or the skeleton is no known layout.
std::optional<Parts> ParseSdp(const std::string& sdp) {
  Parts parts;
  std::vector<std::string> skeleton;
  bool have_setup = false, have_fp = false;
  std::istringstream in(sdp);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || StartsWith(line, "o=") || StartsWith(line, "c=") || line == "a=end-of-candidates") continue;
    if (StartsWith(line, "m=")) {
      // m=<media> <port> <proto...>: the port is the default candidate's, session data.
      const size_t a = line.find(' '), b = a == std::string::npos ? a : line.find(' ', a + 1);
      if (b == std::string::npos) return std::nullopt;
      skeleton.push_back(line.substr(0, a) + " 9" + line.substr(b));
    } else if (StartsWith(line, "a=setup:")) {
      const std::string v = line.substr(8);
      int found = -1;
      for (int i = 0; i < 3; ++i) {
        if (v == kSetups[i]) found = i;
      }
      if (found < 0 || (have_setup && parts.setup != found)) return std::nullopt;
      parts.setup = uint8_t(found);
      have_setup = true;
    } else if (StartsWith(line, "a=ice-ufrag:")) {
      if (!parts.ufrag.empty() && parts.ufrag != line.substr(12)) return std::nullopt;
      parts.ufrag = line.substr(12);
    } else if (StartsWith(line, "a=ice-pwd:")) {
      if (!parts.pwd.empty() && parts.pwd != line.substr(10)) return std::nullopt;
      parts.pwd = line.substr(10);
    } else if (StartsWith(line, "a=fingerprint:")) {
      if (!StartsWith(line, "a=fingerprint:sha-256 ") || have_fp) return std::nullopt;
      const std::string hex = line.substr(22);
      if (hex.size() != 32 * 3 - 1) return std::nullopt;
      for (size_t i = 0; i < 32; ++i) {
        const int hi = HexDigit(hex[i * 3]), lo = HexDigit(hex[i * 3 + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        parts.fingerprint[i] = uint8_t(hi << 4 | lo);
      }
      have_fp = true;
    } else if (StartsWith(line, "a=candidate:")) {
      Candidate c;
      if (ParseCandidate(line.substr(12), c) && parts.candidates.size() < 16) parts.candidates.push_back(c);
    } else {
      skeleton.push_back(line);
    }
  }
  if (!have_setup || !have_fp || parts.ufrag.empty() || parts.ufrag.size() > 255 || parts.pwd.empty() ||
      parts.pwd.size() > 255) {
    return std::nullopt;
  }
  for (size_t i = 0; i < kLayouts.size(); ++i) {
    const auto& layout = kLayouts[i];
    if (layout.size() != skeleton.size()) continue;
    bool same = true;
    for (size_t k = 0; k < layout.size() && same; ++k) same = skeleton[k] == layout[k];
    if (same) {
      parts.layout = uint8_t(i);
      return parts;
    }
  }
  return std::nullopt;
}

std::string Pack(const Parts& p) {
  std::string out;
  out += char(p.layout);
  out += char(p.setup);
  out += char(p.ufrag.size());
  out += p.ufrag;
  out += char(p.pwd.size());
  out += p.pwd;
  out.append(reinterpret_cast<const char*>(p.fingerprint.data()), p.fingerprint.size());
  out += char(p.candidates.size());
  for (const Candidate& c : p.candidates) {
    out += char(c.type | (c.v6 ? 4 : 0));
    out.append(reinterpret_cast<const char*>(c.addr.data()), c.v6 ? 16 : 4);
    out += char(c.port >> 8);
    out += char(c.port & 0xFF);
  }
  return out;
}

bool IceChars(const std::string& s) {
  // ice-char only (RFC 8839: ALPHA / DIGIT / "+" / "/"), so a pasted code can't add SDP lines.
  for (const char ch : s) {
    const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '+' ||
                    ch == '/';
    if (!ok) return false;
  }
  return !s.empty();
}

std::optional<Parts> Unpack(const std::string& in) {
  Parts p;
  size_t pos = 0;
  const auto need = [&](size_t n) { return pos + n <= in.size(); };
  if (!need(3)) return std::nullopt;
  p.layout = uint8_t(in[pos++]);
  p.setup = uint8_t(in[pos++]);
  if (p.layout >= kLayouts.size() || p.setup > 2) return std::nullopt;
  size_t n = uint8_t(in[pos++]);
  if (!need(n + 1)) return std::nullopt;
  p.ufrag = in.substr(pos, n);
  pos += n;
  n = uint8_t(in[pos++]);
  if (!need(n + 32 + 1)) return std::nullopt;
  p.pwd = in.substr(pos, n);
  pos += n;
  for (auto& b : p.fingerprint) b = uint8_t(in[pos++]);
  const size_t count = uint8_t(in[pos++]);
  if (count > 16) return std::nullopt;
  for (size_t i = 0; i < count; ++i) {
    if (!need(1)) return std::nullopt;
    Candidate c;
    const uint8_t flags = uint8_t(in[pos++]);
    if (flags > 7) return std::nullopt;
    c.type = flags & 3;
    c.v6 = (flags & 4) != 0;
    const size_t len = c.v6 ? 16 : 4;
    if (!need(len + 2)) return std::nullopt;
    for (size_t k = 0; k < len; ++k) c.addr[k] = uint8_t(in[pos++]);
    c.port = uint16_t((uint8_t(in[pos]) << 8) | uint8_t(in[pos + 1]));
    pos += 2;
    p.candidates.push_back(c);
  }
  if (pos != in.size() || !IceChars(p.ufrag) || !IceChars(p.pwd)) return std::nullopt;
  return p;
}

// The layout's lines with the session data put back: the fingerprint before the first media
// section, a c= line after each m= line, and setup, ICE credentials at the end of each section, the
// candidates in the first one (all sections share one transport: BUNDLE).
std::string RebuildSdp(const Parts& p) {
  std::string fingerprint = "a=fingerprint:sha-256 ";
  char hex[4];
  for (size_t i = 0; i < p.fingerprint.size(); ++i) {
    std::snprintf(hex, sizeof hex, i ? ":%02X" : "%02X", p.fingerprint[i]);
    fingerprint += hex;
  }
  std::string candidates;
  static constexpr uint32_t kTypePreference[] = {126, 100, 110, 0};
  for (size_t i = 0; i < p.candidates.size(); ++i) {
    const Candidate& c = p.candidates[i];
    char address[64] = {};
    inet_ntop(c.v6 ? AF_INET6 : AF_INET, c.addr.data(), address, sizeof address);
    // RFC 8445 5.1.2.1: type preference, then the order the other side listed them in.
    const uint32_t priority = (kTypePreference[c.type] << 24) | (uint32_t(65535 - i) << 8) | 255;
    candidates += "a=candidate:" + std::to_string(i + 1) + " 1 UDP " + std::to_string(priority) + " " + address +
                  " " + std::to_string(c.port) + " typ " + kTypeNames[c.type];
    if (c.type != kHost) candidates += c.v6 ? " raddr :: rport 0" : " raddr 0.0.0.0 rport 0";
    candidates += "\r\n";
  }
  const std::string section_end = std::string("a=setup:") + kSetups[p.setup] + "\r\na=ice-ufrag:" + p.ufrag +
                                  "\r\na=ice-pwd:" + p.pwd + "\r\n";

  std::string sdp;
  int sections = 0;
  const auto close_section = [&] {
    if (sections == 0) return;
    sdp += section_end;
    if (sections == 1) sdp += candidates + "a=end-of-candidates\r\n";
  };
  for (const char* line : kLayouts[p.layout]) {
    const std::string l = line;
    if (StartsWith(l, "m=")) {
      if (sections == 0) sdp += fingerprint + "\r\n";
      close_section();
      ++sections;
      sdp += l + "\r\nc=IN IP4 0.0.0.0\r\n";
      continue;
    }
    sdp += l + "\r\n";
    if (l == "v=0") sdp += "o=rtc 0 0 IN IP4 127.0.0.1\r\n";
  }
  close_section();
  return sdp;
}

}  // namespace

std::string EncodeCode(CodeKind kind, const std::string& sdp) {
  // Version 4 (2026-12-14) only for the H.265 layouts 5-8: an older add-on reads 3 (layouts 0-4) and calls a 4 newer.
  if (const auto parts = ParseSdp(sdp)) {
    return Prefix(kind, parts->layout >= kFirstHevcLayout ? 4 : 3) + Base64UrlEncode(Pack(*parts));
  }
  return Prefix(kind, 1) + Base64UrlEncode(sdp);
}

// What may stand in front of a pasted code: white space, and a UTF-8 byte order mark (Windows PowerShell writes one to a
// program's input).
constexpr char kBeforeCode[] = " \r\n\t\xEF\xBB\xBF";

bool IsNewerCode(const std::string& code) {
  const size_t s = code.find_first_not_of(kBeforeCode);
  if (s == std::string::npos || code.size() < s + 5) return false;
  return code.compare(s, 2, "SK") == 0 && (code[s + 2] == 'J' || code[s + 2] == 'R') && code[s + 3] > '4' &&
         code[s + 3] <= '9' && code[s + 4] == '.';
}

std::optional<std::string> DecodeCode(CodeKind kind, const std::string& code) {
  // A real code is about 110 characters (SKJ4) or a few KiB (SKJ1, a whole SDP); a longer text is no code
  // and never reaches the SDP parser (security review 2026-12-13).
  if (code.size() > 16384) return std::nullopt;
  const size_t start = code.find_first_not_of(kBeforeCode);
  if (start == std::string::npos) return std::nullopt;
  for (const int version : {4, 3, 1}) {
    const std::string prefix = Prefix(kind, version);
    if (code.compare(start, prefix.size(), prefix) != 0) continue;
    const auto raw = Base64UrlDecode(code.substr(start + prefix.size()));
    if (!raw) return std::nullopt;
    if (version == 1) return raw->rfind("v=0", 0) == 0 ? raw : std::nullopt;
    const auto parts = Unpack(*raw);
    if (!parts) return std::nullopt;
    return RebuildSdp(*parts);
  }
  return std::nullopt;
}

}  // namespace coop
