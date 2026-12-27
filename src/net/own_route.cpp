#include "net/own_route.h"

#include "net/sockets.h"

#ifdef _WIN32
#include <iphlpapi.h>

#include <cwctype>
#include <iterator>
#include <string>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#else
#include <cstdio>
#include <cstring>
#endif

namespace coop::net {

#ifdef _WIN32

std::optional<OwnRoute> RouteToInternet() {
  // An address nobody has (192.0.2.1, RFC 5737): the route to it is the one to the rest of the world.
  SOCKADDR_INET to{};
  to.Ipv4.sin_family = AF_INET;
  to.Ipv4.sin_addr.s_addr = htonl(0xC0000201);
  MIB_IPFORWARD_ROW2 route{};
  SOCKADDR_INET from{};
  if (GetBestRoute2(nullptr, 0, nullptr, &to, 0, &route, &from) != NO_ERROR) return std::nullopt;
  OwnRoute found;
  found.local_ip = ntohl(from.Ipv4.sin_addr.s_addr);
  found.gateway = route.NextHop.si_family == AF_INET ? ntohl(route.NextHop.Ipv4.sin_addr.s_addr) : 0;
  MIB_IF_ROW2 card{};
  card.InterfaceIndex = route.InterfaceIndex;
  if (GetIfEntry2(&card) == NO_ERROR) {
    // WireGuard and Wintun say "virtual", Windows' own VPNs PPP or tunnel; others only say it in their name, or not at all
    // (IsVpnCard).
    RouteCard c;
    c.gateway = found.gateway;
    c.hardware = card.InterfaceAndOperStatusFlags.HardwareInterface;
    c.kind_vpn = card.Type == IF_TYPE_PPP || card.Type == IF_TYPE_TUNNEL || card.Type == IF_TYPE_PROP_VIRTUAL;
    std::wstring name(card.Description, wcsnlen(card.Description, std::size(card.Description)));
    for (wchar_t& letter : name) letter = wchar_t(std::towlower(letter));
    for (const wchar_t* word : {L"tap-", L"vpn", L"wireguard", L"wintun", L"tailscale", L"zerotier", L"anyconnect", L"fortinet",
                                L"pangp", L"globalprotect", L"juniper", L"pulse secure", L"check point", L"sonicwall", L"citrix", L"zscaler",
                                L"nordlynx"}) {
      if (name.find(word) != std::wstring::npos) c.kind_vpn = true;
    }
    // Windows' own stand-ins for a real card, a virtual machine's switch and a team of cards: a second real card beside them
    // (Wi-Fi) doesn't make them a VPN.
    for (const wchar_t* word : {L"hyper-v virtual ethernet", L"multiplexor"}) {
      if (name.find(word) != std::wstring::npos) c.hardware = true;
    }
    MIB_UNICASTIPADDRESS_ROW address{};
    InitializeUnicastIpAddressEntry(&address);
    address.InterfaceIndex = route.InterfaceIndex;
    address.Address = from;
    if (GetUnicastIpAddressEntry(&address) == NO_ERROR) c.prefix = address.OnLinkPrefixLength;
    // Any route over a router counts, not only the one to everywhere: some VPNs take that away and leave the one to their
    // own server.
    if (!c.hardware) {
      MIB_IPFORWARD_TABLE2* routes = nullptr;
      if (GetIpForwardTable2(AF_INET, &routes) == NO_ERROR) {
        for (ULONG i = 0; i < routes->NumEntries && !c.hardware_router; ++i) {
          const MIB_IPFORWARD_ROW2& r = routes->Table[i];
          if (r.InterfaceIndex == route.InterfaceIndex || r.NextHop.Ipv4.sin_addr.s_addr == 0) continue;
          MIB_IF_ROW2 other{};
          other.InterfaceIndex = r.InterfaceIndex;
          c.hardware_router = GetIfEntry2(&other) == NO_ERROR && other.InterfaceAndOperStatusFlags.HardwareInterface &&
                              other.OperStatus == IfOperStatusUp;
        }
        FreeMibTable(routes);
      }
    }
    found.vpn = IsVpnCard(c);
  }
  return found;
}

#else

std::optional<OwnRoute> RouteToInternet() {
  FILE* routes = std::fopen("/proc/net/route", "r");
  if (!routes) return std::nullopt;
  char line[512];
  std::optional<OwnRoute> found;
  unsigned best = ~0u;
  while (std::fgets(line, sizeof line, routes)) {
    char card[64];
    unsigned to = 0, gateway = 0, flags = 0, metric = 0, mask = 0;
    if (std::sscanf(line, "%63s %x %x %x %*d %*d %u %x", card, &to, &gateway, &flags, &metric, &mask) != 6) continue;
    if (to != 0 || mask != 0 || !(flags & 1) || metric >= best) continue;
    best = metric;
    OwnRoute own;
    own.gateway = ntohl(gateway);
    for (const char* start : {"tun", "tap", "wg", "ppp", "tailscale", "zt"}) {
      if (std::strncmp(card, start, std::strlen(start)) == 0) own.vpn = true;
    }
    found = own;
  }
  std::fclose(routes);
  if (!found) return found;
  // A UDP socket that is only "connected" sends nothing, and the system fills in the address it would send from.
  const Socket s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == kNoSocket) return found;
  sockaddr_in there{}, own{};
  there.sin_family = AF_INET;
  there.sin_addr.s_addr = htonl(0xC0000201);
  there.sin_port = htons(9);
  SocketLength length = sizeof own;
  if (connect(s, reinterpret_cast<const sockaddr*>(&there), sizeof there) == 0 &&
      getsockname(s, reinterpret_cast<sockaddr*>(&own), &length) == 0) {
    found->local_ip = ntohl(own.sin_addr.s_addr);
  }
  CloseSocket(s);
  return found;
}

#endif

}  // namespace coop::net
