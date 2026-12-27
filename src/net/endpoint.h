// An IPv4 address with its port, and the few STUN messages (RFC 8489) this program writes and reads itself. libjuice does the
// connection's own; these are for the look at the router (net/nat_probe.h) and for the packets that open it (net/connect_help.h).
#pragma once

#include <algorithm>
#include <array>
#include <compare>
#include <cstdint>
#include <cstring>
#include <optional>
#include <random>
#include <string>

#include "net/sockets.h"

namespace coop::net {

struct Endpoint {
  uint32_t ip = 0;  // host byte order
  uint16_t port = 0;
  auto operator<=>(const Endpoint&) const = default;
};

inline sockaddr_in ToSockaddr(const Endpoint& e) {
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_addr.s_addr = htonl(e.ip);
  to.sin_port = htons(e.port);
  return to;
}
inline Endpoint FromSockaddr(const sockaddr_in& from) { return {ntohl(from.sin_addr.s_addr), ntohs(from.sin_port)}; }

inline std::optional<uint32_t> ParseIp(const std::string& text) {
  in_addr v4{};
  if (inet_pton(AF_INET, text.c_str(), &v4) != 1) return std::nullopt;
  return ntohl(v4.s_addr);
}
inline std::string IpText(uint32_t ip) {
  in_addr v4{};
  v4.s_addr = htonl(ip);
  char text[INET_ADDRSTRLEN] = {};
  return inet_ntop(AF_INET, &v4, text, sizeof text) ? std::string(text) : std::string();
}

// A home network's address (RFC 1918).
inline bool IsHomeIp(uint32_t ip) {
  return (ip >> 24) == 10 || (ip >> 20) == (172u << 4 | 1) || (ip >> 16) == (192u << 8 | 168);
}
// An address of the internet: no home network, no provider's inner network (100.64/10, RFC 6598), nothing special.
inline bool IsInternetIp(uint32_t ip) {
  const uint32_t a = ip >> 24;
  return a != 0 && a != 127 && a < 224 && !IsHomeIp(ip) && (ip >> 22) != (100u << 2 | 1) &&
         (ip >> 16) != (169u << 8 | 254) && (ip >> 8) != 0xC00000 && (ip >> 8) != 0xC00002 && (ip >> 17) != (198u << 7 | 9) &&
         (ip >> 8) != 0xC63364 && (ip >> 8) != 0xCB0071;
}

// A UDP socket at `at` (port 0: any), 0.0.0.0 for every network card; kNoSocket when Windows or Linux refuses.
inline Socket OpenUdp(const Endpoint& at = {}) {
  const Socket s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == kNoSocket) return s;
  IgnoreUnreachable(s);
  DontBlock(s);
  const sockaddr_in own = ToSockaddr(at);
  if (bind(s, reinterpret_cast<const sockaddr*>(&own), sizeof own) != 0) {
    CloseSocket(s);
    return kNoSocket;
  }
  return s;
}
inline Endpoint OwnEndpoint(Socket s) {
  sockaddr_in own{};
  SocketLength length = sizeof own;
  if (getsockname(s, reinterpret_cast<sockaddr*>(&own), &length) != 0) return {};
  return FromSockaddr(own);
}
inline bool SendTo(Socket s, const Endpoint& to, const void* data, size_t size) {
  const sockaddr_in there = ToSockaddr(to);
  return sendto(s, static_cast<const char*>(data), int(size), 0, reinterpret_cast<const sockaddr*>(&there), sizeof there) ==
         int(size);
}
// The next waiting packet's size, -1 for none.
inline int ReceiveFrom(Socket s, void* data, size_t size, Endpoint* from) {
  sockaddr_in there{};
  SocketLength length = sizeof there;
  const int got = int(recvfrom(s, static_cast<char*>(data), int(size), 0, reinterpret_cast<sockaddr*>(&there), &length));
  if (got >= 0 && from) *from = FromSockaddr(there);
  return got;
}

using StunId = std::array<uint8_t, 12>;

inline StunId NewStunId() {
  std::random_device random;
  StunId id;
  for (auto& b : id) b = uint8_t(random());
  return id;
}

// A header alone: a request (0x0001) asks a STUN server for the address it sees, an indication (0x0011) says nothing and is
// answered by nobody.
constexpr uint16_t kStunRequest = 0x0001, kStunIndication = 0x0011, kStunAnswer = 0x0101;
inline std::array<uint8_t, 20> StunHeader(uint16_t type, const StunId& id) {
  std::array<uint8_t, 20> out{uint8_t(type >> 8), uint8_t(type), 0, 0, 0x21, 0x12, 0xA4, 0x42};
  std::copy(id.begin(), id.end(), out.begin() + 8);
  return out;
}

// The IPv4 address in a server's answer to the request with this id; nullopt for anything else, however damaged.
inline std::optional<Endpoint> ParseStunAnswer(const uint8_t* data, size_t size, const StunId& id) {
  if (size < 20 || data[0] != (kStunAnswer >> 8) || data[1] != (kStunAnswer & 0xFF)) return std::nullopt;
  if (data[4] != 0x21 || data[5] != 0x12 || data[6] != 0xA4 || data[7] != 0x42) return std::nullopt;
  if (!std::equal(id.begin(), id.end(), data + 8)) return std::nullopt;
  const size_t end = 20 + size_t(data[2] << 8 | data[3]);
  if (end > size) return std::nullopt;
  std::optional<Endpoint> plain;
  for (size_t at = 20; at + 4 <= end;) {
    const unsigned type = unsigned(data[at] << 8 | data[at + 1]);
    const size_t length = size_t(data[at + 2] << 8 | data[at + 3]);
    const uint8_t* value = data + at + 4;
    if (at + 4 + length > end) return std::nullopt;
    if ((type == 0x0020 || type == 0x0001) && length == 8 && value[1] == 1) {
      Endpoint found;
      found.port = uint16_t(value[2] << 8 | value[3]);
      found.ip = uint32_t(value[4]) << 24 | uint32_t(value[5]) << 16 | uint32_t(value[6]) << 8 | value[7];
      if (type == 0x0020) {  // XOR-MAPPED-ADDRESS: with the magic number over it
        found.port ^= 0x2112;
        found.ip ^= 0x2112A442;
        if (found.port == 0 || found.ip == 0) return std::nullopt;
        return found;
      }
      if (found.port != 0 && found.ip != 0) plain = found;
    }
    at += 4 + ((length + 3) & ~size_t(3));
  }
  return plain;
}

}  // namespace coop::net
