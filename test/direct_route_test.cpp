// direct_route_test: which network card the guest ties the connection to (src/direct_route.h), with made-up addresses and
// routes. Exit code 0 when all pass.
#include <cstdio>
#include <string>

#include "direct_route.h"

namespace {

int failed = 0;

constexpr uint32_t Ip(int a, int b, int c, int d) { return uint32_t(a) << 24 | uint32_t(b) << 16 | uint32_t(c) << 8 | uint32_t(d); }

void Check(const char* what, bool ok) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  failed += ok ? 0 : 1;
}

}  // namespace

int main() {
  using coop::LocalAddress;
  constexpr uint32_t kCable = 7, kVpn = 20, kVirtual = 30;
  const LocalAddress cable{Ip(10, 1, 2, 50), 24, kCable};
  const LocalAddress vpn{Ip(100, 64, 0, 9), 32, kVpn};
  const LocalAddress machines{Ip(172, 20, 0, 1), 20, kVirtual};  // a virtual machines' network, on both PCs alike
  const uint32_t other = Ip(10, 1, 2, 60);

  const auto over = [](uint32_t card) { return [card](uint32_t) { return card; }; };
  Check("one network, a VPN's detour: the cable", coop::ChooseDirect({other}, {vpn, cable}, over(kVpn)) == cable.address);
  Check("one network, the direct way: nothing to do", coop::ChooseDirect({other}, {vpn, cable}, over(kCable)) == 0);
  Check("another network (a friend elsewhere): nothing to do",
        coop::ChooseDirect({Ip(10, 9, 9, 60)}, {vpn, cable}, over(kVpn)) == 0);
  Check("only the VPN's address fits: nothing to do", coop::ChooseDirect({Ip(100, 64, 0, 3)}, {vpn, cable}, over(kVpn)) == 0);
  Check("the route is unknown: nothing to do", coop::ChooseDirect({other}, {cable}, over(0)) == 0);
  Check("the same address as ours is not the other PC",
        coop::ChooseDirect({Ip(172, 20, 0, 1)}, {machines}, over(kCable)) == 0);
  Check("two shared networks, one direct: nothing to do",
        coop::ChooseDirect({other, Ip(172, 20, 0, 5)}, {cable, machines},
                           [](uint32_t to) { return (to >> 24) == 172 ? kVirtual : kVpn; }) == 0);
  Check("no addresses", coop::ChooseDirect({}, {cable}, over(kVpn)) == 0);

  const std::string sdp =
      "v=0\r\na=candidate:1 1 UDP 2130706431 10.1.2.60 50000 typ host\r\n"
      "a=candidate:2 1 UDP 2130706175 fd00::5 50000 typ host\r\n"
      "a=candidate:3 1 UDP 1694498815 203.0.113.7 50000 typ srflx raddr 0.0.0.0 rport 0\r\n"
      "a=candidate:broken\r\na=end-of-candidates\r\n";
  const auto hosts = coop::HostAddresses(sdp);
  Check("a description's own IPv4 addresses only", hosts.size() == 1 && hosts[0] == other);
  // This PC's real cards and routes: a documentation address is on nobody's network.
  Check("this PC, a friend elsewhere: nothing to do",
        coop::DirectAddress("a=candidate:1 1 UDP 1 192.0.2.77 50000 typ host\r\n").empty());
  Check("private addresses", coop::IsPrivateAddress("10.1.2.60") && coop::IsPrivateAddress("192.168.0.9") &&
                                 coop::IsPrivateAddress("172.16.0.1") && coop::IsPrivateAddress("172.31.255.1") &&
                                 coop::IsPrivateAddress("127.0.0.1") && coop::IsPrivateAddress("fe80::1"));
  Check("not private", !coop::IsPrivateAddress("203.0.113.7") && !coop::IsPrivateAddress("172.32.0.1") &&
                           !coop::IsPrivateAddress("172.15.0.1") && !coop::IsPrivateAddress("100.64.0.3") &&
                           !coop::IsPrivateAddress("192.169.0.1") && !coop::IsPrivateAddress("2001:db8::7") &&
                           !coop::IsPrivateAddress("?") && !coop::IsPrivateAddress(""));
  std::printf("%d failed\n", failed);
  return failed ? 1 : 0;
}
