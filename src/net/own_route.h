// The way this PC's packets take to the internet: the home router, and whether a VPN sits in between.
#pragma once

#include <cstdint>
#include <optional>

namespace coop::net {

struct OwnRoute {
  uint32_t local_ip = 0;  // IPv4, host byte order: this PC's address on that network card
  uint32_t gateway = 0;   // the router, 0 for a card without one (most VPNs)
  bool vpn = false;       // the card is a VPN's
};

// What is known about the card the packets go out by, for the question whether it is a VPN's.
struct RouteCard {
  bool kind_vpn = false;         // its type or name says so
  bool hardware = false;         // a real network card, not a program's
  int prefix = 0;                // of its own address: 32 on a line with one far end
  uint32_t gateway = 0;
  bool hardware_router = false;  // a real card of this PC, another one than this, has a router as well
};
// Names alone miss most company VPNs. What none of them can hide while everything goes through them: the tunnel itself needs
// a real network card and its router underneath. A virtual card in front of nothing (a virtual machine's switch, which takes
// the real card's address over) is a normal home network.
inline bool IsVpnCard(const RouteCard& c) {
  return c.kind_vpn || (!c.hardware && (c.hardware_router || c.gateway == 0 || c.prefix == 32));
}

// nullopt without a way to the internet. Only asks Windows or Linux, sends nothing.
std::optional<OwnRoute> RouteToInternet();

}  // namespace coop::net
