#include "direct_route.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <iphlpapi.h>

#include <sstream>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace coop {

std::vector<uint32_t> HostAddresses(const std::string& sdp) {
  std::vector<uint32_t> found;
  std::istringstream in(sdp);
  std::string line;
  while (std::getline(in, line)) {
    if (line.rfind("a=candidate:", 0) != 0) continue;
    // <foundation> <component> <transport> <priority> <address> <port> typ <type>
    std::istringstream words(line.substr(12));
    std::string foundation, component, transport, priority, address, port, typ, type;
    if (!(words >> foundation >> component >> transport >> priority >> address >> port >> typ >> type)) continue;
    in_addr v4{};
    if (type == "host" && inet_pton(AF_INET, address.c_str(), &v4) == 1) found.push_back(ntohl(v4.s_addr));
  }
  return found;
}

uint32_t ChooseDirect(const std::vector<uint32_t>& remote, const std::vector<LocalAddress>& local,
                      const std::function<uint32_t(uint32_t)>& route_interface) {
  uint32_t detour = 0;
  for (const uint32_t other : remote) {
    for (const LocalAddress& mine : local) {
      // A /32 (a VPN's own address) holds no other PC; a /0 says nothing.
      if (mine.prefix < 1 || mine.prefix > 31 || mine.address == other) continue;
      const uint32_t mask = ~uint32_t(0) << (32 - mine.prefix);
      if ((mine.address & mask) != (other & mask)) continue;
      const uint32_t over = route_interface(other);
      if (over == 0) continue;
      if (over == mine.interface_index) return 0;
      if (detour == 0) detour = mine.address;
    }
  }
  return detour;
}

std::string DirectAddress(const std::string& sdp) {
  const std::vector<uint32_t> remote = HostAddresses(sdp);
  if (remote.empty()) return {};

  std::vector<LocalAddress> local;
  MIB_UNICASTIPADDRESS_TABLE* table = nullptr;
  if (GetUnicastIpAddressTable(AF_INET, &table) != NO_ERROR) return {};
  for (ULONG i = 0; i < table->NumEntries; ++i) {
    const MIB_UNICASTIPADDRESS_ROW& row = table->Table[i];
    // Only a card that is up: an unplugged one keeps its address for a while.
    MIB_IF_ROW2 card{};
    card.InterfaceIndex = row.InterfaceIndex;
    if (GetIfEntry2(&card) != NO_ERROR || card.OperStatus != IfOperStatusUp) continue;
    local.push_back({ntohl(row.Address.Ipv4.sin_addr.s_addr), row.OnLinkPrefixLength, row.InterfaceIndex});
  }
  FreeMibTable(table);

  const uint32_t chosen = ChooseDirect(remote, local, [](uint32_t other) -> uint32_t {
    SOCKADDR_INET to{};
    to.Ipv4.sin_family = AF_INET;
    to.Ipv4.sin_addr.s_addr = htonl(other);
    MIB_IPFORWARD_ROW2 route{};
    SOCKADDR_INET from{};
    return GetBestRoute2(nullptr, 0, nullptr, &to, 0, &route, &from) == NO_ERROR ? route.InterfaceIndex : 0;
  });
  if (chosen == 0) return {};
  in_addr v4{};
  v4.s_addr = htonl(chosen);
  char text[INET_ADDRSTRLEN] = {};
  return inet_ntop(AF_INET, &v4, text, sizeof text) ? std::string(text) : std::string();
}

bool IsPrivateAddress(const std::string& address) {
  in_addr v4{};
  if (inet_pton(AF_INET, address.c_str(), &v4) == 1) {
    const uint32_t ip = ntohl(v4.s_addr);
    return (ip >> 24) == 10 || (ip >> 20) == (172u << 4 | 1) || (ip >> 16) == (192u << 8 | 168) || (ip >> 24) == 127;
  }
  in6_addr v6{};
  if (inet_pton(AF_INET6, address.c_str(), &v6) != 1) return false;
  return IN6_IS_ADDR_LINKLOCAL(&v6) || IN6_IS_ADDR_LOOPBACK(&v6);
}

}  // namespace coop
