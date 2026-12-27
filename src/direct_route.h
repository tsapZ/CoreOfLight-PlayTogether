// Two PCs on one home network, and a VPN on one of them that has its own route to the other PC (seen with
// Tailscale with a subnet router announced 10.x.x.x/32). The laptop's packets then take the VPN's detour
// and arrive from another address, the PC answers straight, and no pair of addresses ever works in both directions:
// "connection failed". The way out is to tie the connection to the network card that both PCs share.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace coop {

struct LocalAddress {
  uint32_t address = 0;  // IPv4, host byte order
  int prefix = 0;        // the length of its network's prefix
  uint32_t interface_index = 0;
};

// The IPv4 addresses of the network cards of the PC that made this description (its "typ host" candidates), host byte
// order.
std::vector<uint32_t> HostAddresses(const std::string& sdp);

// The local address to tie the connection to, 0 for none: one whose network also holds an address of the other PC,
// while the route to that address leaves over another network card. 0 as soon as one shared network is reached
// directly. `route_interface`: the network card Windows sends packets to that address over (0: unknown).
uint32_t ChooseDirect(const std::vector<uint32_t>& remote, const std::vector<LocalAddress>& local,
                      const std::function<uint32_t(uint32_t)>& route_interface);

// ChooseDirect with this PC's network cards and routes: the address as text for rtc::Configuration::bindAddress, empty
// when Windows' own choice is right.
std::string DirectAddress(const std::string& sdp);

// An address out of a private network (10.x, 172.16-31.x, 192.168.x, fe80:, this PC itself). A connection between two of
// them does not cross the internet, except inside some VPNs (the caller looks at the ping as well).
bool IsPrivateAddress(const std::string& address);

}  // namespace coop
