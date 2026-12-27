// router_port_test: asking the home router for a port (src/net/router_port.h). The readers of its answers with whole, cut and
// malformed ones, and the asking itself against a stand-in router on loopback (test/fake_router.h). Exit code 0 when all pass.
#include <chrono>
#include <cstdio>
#include <random>
#include <string>
#include <thread>

#include "fake_router.h"
#include "net/nat_probe.h"
#include "net/own_route.h"
#include "net/pace.h"
#include "net/router_port.h"

using namespace coop::net;

namespace {

int failures = 0;

void Check(bool ok, const std::string& what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  std::fflush(stdout);
  if (!ok) ++failures;
}

const uint8_t* Bytes(const std::string& s) { return reinterpret_cast<const uint8_t*>(s.data()); }

void PcpAndPmp() {
  PcpNonce nonce{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  std::vector<uint8_t> ask = PcpRequest(nonce, 0xC0A80005, 4000, 4001, 600);
  Check(ask.size() == 60 && ask[0] == 2 && ask[1] == 1 && ask[7] == 0x58 && ask[18] == 0xFF && ask[20] == 0xC0 && ask[36] == 17,
        "PCP request: 60 bytes, version 2, MAP, 600 s, our address, UDP");
  std::vector<uint8_t> answer = ask;
  answer[1] = 0x81;
  answer[3] = 0;
  answer[42] = 0x20;
  answer[43] = 0x01;
  answer[56] = 8;
  answer[57] = 8;
  answer[58] = 4;
  answer[59] = 4;
  const auto good = ParsePcp(answer.data(), answer.size(), nonce, 4000);
  Check(good && good->result == 0 && good->outside == Endpoint{0x08080404, 0x2001} && good->lifetime_s == 600, "PCP answer read");
  bool none = true;
  for (size_t n = 0; n < answer.size(); ++n) none = none && !ParsePcp(answer.data(), n, nonce, 4000);
  Check(none, "every cut PCP answer refused");
  Check(!ParsePcp(answer.data(), answer.size(), nonce, 4001), "PCP answer for another port refused");
  auto other = nonce;
  other[3] ^= 1;
  Check(!ParsePcp(answer.data(), answer.size(), other, 4000), "PCP answer with another nonce refused");
  auto request = answer;
  request[1] = 1;
  Check(!ParsePcp(request.data(), request.size(), nonce, 4000), "a PCP request is no answer");
  auto refused = answer;
  refused[3] = 2;
  const auto no = ParsePcp(refused.data(), 24, nonce, 4000);
  Check(no && no->result == 2, "a short PCP error read");
  auto zero = answer;
  zero[42] = zero[43] = 0;
  Check(!ParsePcp(zero.data(), zero.size(), nonce, 4000), "PCP: port 0 is no port");

  const std::string address("\0\x80\0\0\0\0\0\1\x08\x08\x04\x04", 12);
  const auto ip = ParsePmp(Bytes(address), address.size(), 4000);
  Check(ip && ip->is_address && ip->ip == 0x08080404, "NAT-PMP address read");
  const std::string map("\0\x81\0\0\0\0\0\1\x0F\xA0\x20\x01\0\0\x02\x58", 16);
  const auto open = ParsePmp(Bytes(map), map.size(), 4000);
  Check(open && !open->is_address && open->outside == 0x2001 && open->lifetime_s == 600, "NAT-PMP port read");
  Check(!ParsePmp(Bytes(map), map.size(), 4001), "NAT-PMP answer for another port refused");
  none = true;
  for (size_t n = 0; n < map.size(); ++n) none = none && !ParsePmp(Bytes(map), n, 4000);
  for (size_t n = 0; n < address.size(); ++n) none = none && !ParsePmp(Bytes(address), n, 4000);
  Check(none, "every cut NAT-PMP answer refused");
}

void Texts() {
  const auto url = ParseHttpUrl("http://192.168.0.1:49152/a/b.xml?x=1");
  Check(url && url->ip == 0xC0A80001 && url->port == 49152 && url->path == "/a/b.xml?x=1", "a description's address read");
  bool none = true;
  for (const char* bad : {"", "http://", "https://192.168.0.1/", "http://router.local/x", "http://192.168.0.1:0/", "http://192.168.0.1:99999/",
                          "http://192.168.0.1:80 /x", "http://192.168.0.1/x\r\nHost: y", "http://192.168.0.1:8x/", "http://user@192.168.0.1/",
                          "ftp://192.168.0.1/", "http://192.168.0.1.5/", "http://:80/"}) {
    if (ParseHttpUrl(bad)) {
      std::printf("     taken: %s\n", bad);
      none = false;
    }
  }
  Check(none && !ParseHttpUrl("http://192.168.0.1/" + std::string(600, 'a')), "addresses that are none refused");

  const std::string ssdp = "HTTP/1.1 200 OK\r\nST: x\r\nlocation:http://192.168.0.1:80/d.xml\r\n\r\n";
  Check(ParseSsdpAnswer(ssdp).has_value(), "a search answer read, whatever its letters' case");
  Check(!ParseSsdpAnswer("NOTIFY * HTTP/1.1\r\nLOCATION: http://192.168.0.1/\r\n\r\n") && !ParseSsdpAnswer("HTTP/1.1 200 OK\r\n\r\n") &&
            !ParseSsdpAnswer("") && !ParseSsdpAnswer("HTTP/1.1 404 No\r\nLOCATION: http://192.168.0.1/\r\n\r\n"),
        "search answers without a description refused");

  const HttpPlace from{0xC0A80001, 80, "/d.xml"};
  const auto one = [&](const std::string& control, const std::string& type = "urn:schemas-upnp-org:service:WANIPConnection:1") {
    return ParseUpnpDescription("<root><serviceList><service><serviceType>" + type + "</serviceType><controlURL>" + control +
                                    "</controlURL></service></serviceList></root>",
                                from);
  };
  Check(one("/ctl").size() == 1 && one("/ctl")[0].control.path == "/ctl" && one("ctl")[0].control.path == "/ctl" &&
            one("http://192.168.0.1:81/x")[0].control.port == 81,
        "a control address read, whole and as a path");
  Check(one("http://192.168.0.7/x").empty() && one("http://8.8.8.8/x").empty(), "a control address on another device refused");
  Check(one("/x y").empty() && one("/x\r\nEvil: 1").empty() && one("").empty(), "a control address that breaks the request refused");
  Check(one("/ctl", "urn:schemas-upnp-org:service:WANCommonInterfaceConfig:1").empty(), "other services left alone");
  Check(ParseUpnpDescription("<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>", from).empty() &&
            ParseUpnpDescription("<service", from).empty() && ParseUpnpDescription("<service/><service/>", from).empty() &&
            ParseUpnpDescription(std::string(300000, '<'), from).empty(),
        "cut and endless descriptions refused");
  std::string many;
  for (int i = 0; i < 50; ++i) {
    many += "<service><serviceType>urn:schemas-upnp-org:service:WANPPPConnection:1</serviceType><controlURL>/c</controlURL></service>";
  }
  Check(ParseUpnpDescription(many, from).size() == 4, "at most four services");

  const std::string plain = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";
  Check(ParseHttpAnswer(plain, false) && ParseHttpAnswer(plain, false)->body == "hello", "a web page read");
  Check(!ParseHttpAnswer(plain.substr(0, plain.size() - 1), false) && !ParseHttpAnswer(plain.substr(0, plain.size() - 1), true),
        "a cut page is not complete");
  const std::string chunks = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nhel\r\n2;x=1\r\nlo\r\n0\r\n\r\n";
  Check(ParseHttpAnswer(chunks, false) && ParseHttpAnswer(chunks, false)->body == "hello", "a page in chunks read");
  Check(!ParseHttpAnswer("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nFFFFFFFF\r\n", true) &&
            !ParseHttpAnswer("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", true) &&
            !ParseHttpAnswer("HTTP/1.1 200 OK\r\nContent-Length: 99999999999\r\n\r\n", true) &&
            !ParseHttpAnswer("HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\n", true) && !ParseHttpAnswer("SSH-2.0-x\r\n\r\n", true),
        "impossible sizes refused");
  Check(XmlText("<a:Envelope><errorCode> 718 </errorCode></a:Envelope>", "errorCode") == "718" && XmlText("<x>1</y>", "x").empty(),
        "an element's text read");
}

// Random damage to real answers: nothing may crash or read past the end (the address sanitizer build says so).
void Damage() {
  std::mt19937 random(7);
  PcpNonce nonce{};
  const std::string pcp = [&] {
    auto v = PcpRequest(nonce, 1, 2, 3, 4);
    v[1] = 0x81;
    return std::string(v.begin(), v.end());
  }();
  const std::string texts[] = {
      pcp, "HTTP/1.1 200 OK\r\nLOCATION: http://192.168.0.1:80/d.xml\r\n\r\n",
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nhel\r\n0\r\n\r\n",
      "<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>/c</controlURL></service>"};
  size_t kept = 0;
  for (int i = 0; i < 200000; ++i) {
    std::string t = texts[random() % 4];
    for (int k = int(random() % 6); k >= 0; --k) t[random() % t.size()] = char(random());
    t.resize(random() % (t.size() + 1));
    t.shrink_to_fit();
    kept += ParsePcp(Bytes(t), t.size(), nonce, 2).has_value() + ParsePmp(Bytes(t), t.size(), 2).has_value();
    kept += ParseSsdpAnswer(t).has_value() + ParseHttpAnswer(t, true).has_value() + ParseUpnpDescription(t, {1, 80, "/"}).size();
    kept += ParseStunAnswer(Bytes(t), t.size(), StunId{}).has_value();
  }
  Check(true, "200000 damaged answers survived (" + std::to_string(kept) + " still read)");
}

void Stun() {
  const StunId id{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  std::string a("\x01\x01\0\x0C\x21\x12\xA4\x42\1\2\3\4\5\6\7\x08\x09\x0A\x0B\x0C\0\x20\0\x08\0\1", 26);
  a += std::string("\x2E\xB2\x29\x1A\xA0\x46", 6);  // 0x0FA0 and 8.8.4.4, with the magic number over them
  const auto seen = ParseStunAnswer(Bytes(a), a.size(), id);
  Check(seen && *seen == Endpoint{0x08080404, 4000}, "a STUN answer read");
  bool none = true;
  for (size_t n = 0; n < a.size(); ++n) none = none && !ParseStunAnswer(Bytes(a), n, id);
  Check(none && !ParseStunAnswer(Bytes(a), a.size(), StunId{}), "cut STUN answers and somebody else's refused");
  const Endpoint x{1, 10}, y{1, 11}, own{5, 10};
  Check(JudgeNat({x, x}, own).kind == NatKind::kNormal && JudgeNat({x, y}, own).kind == NatKind::kStrict &&
            JudgeNat({x, std::nullopt}, own).kind == NatKind::kUnknown && JudgeNat({}, own).kind == NatKind::kUnknown &&
            JudgeNat({own, own}, own).kind == NatKind::kNone && JudgeNat({std::nullopt, x, x, y}, own).kind == NatKind::kStrict,
        "normal, strict, none and unknown told apart");
  Check(IsInternetIp(0x08080808) && !IsInternetIp(0x0A000001) && !IsInternetIp(0x64400001) && IsInternetIp(0x64800001) &&
            !IsInternetIp(0xC0A80001) && !IsInternetIp(0xAC1F0001) && IsInternetIp(0xAC200001) && !IsInternetIp(0x7F000001) &&
            !IsInternetIp(0xC6120001) && !IsInternetIp(0xE0000001),
        "addresses of the internet and others told apart");
}

RouterMapping Wait(const RouterPort& port, int ms) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (port.mapping().result == MapResult::kSearching && std::chrono::steady_clock::now() < until) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return port.mapping();
}

int next_router = 1;

// `within_ms`: how long the answer may take.
void Ask(const std::string& name, fake::RouterSetup setup, MapResult result, MapWay way, uint16_t outside, int within_ms) {
  setup.ip = 0x7F140000 | uint32_t(next_router++) << 8 | 254;  // 127.20.n.254
  if (setup.outside == 0) setup.outside = 0x08080404;
  fake::Router router(setup);
  Check(router.ok, name + ": the stand-in router stands");
  router.Start();
  RouterPort::Options o;
  o.gateway = setup.ip;
  o.local_ip = (setup.ip & 0xFFFFFF00) | 1;
  o.pcp_port = fake::kPcpPort;
  o.ssdp_port = fake::kSsdpPort;
  o.multicast = false;
  const auto start = std::chrono::steady_clock::now();
  RouterMapping got;
  {
    RouterPort port(o, 4000);
    got = Wait(port, 9000);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    Check(got.result == result && got.way == way && (outside == 0 || got.outside.port == outside),
          name + ": result " + std::to_string(int(got.result)) + ", way " + std::to_string(int(got.way)) + ", port " +
              std::to_string(got.outside.port));
    Check(ms <= within_ms, name + ": after " + std::to_string(ms) + " ms");
    if (result == MapResult::kOpen) {
      const auto open = router.open_ports();
      Check(open.size() == 1 && open.begin()->second == Endpoint{o.local_ip, 4000}, name + ": one port open, to us");
      Check(router.last_lifetime() > 0 && router.last_lifetime() <= 600, name + ": for at most ten minutes");
    } else if (result != MapResult::kBehindOther) {
      Check(router.open_ports().empty(), name + ": nothing open");
    }
  }
  const auto closing = std::chrono::steady_clock::now();
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  Check(router.open_ports().empty(), name + ": closed again at the end");
  (void)closing;
}

void Asking() {
  fake::RouterSetup s;
  Ask("nothing speaks", s, MapResult::kNoAnswer, MapWay::kNone, 0, 8300);
  s.pcp = true;
  Ask("PCP", s, MapResult::kOpen, MapWay::kPcp, 4000, 400);
  s.outside_port = 7777;
  Ask("PCP, another port", s, MapResult::kOpen, MapWay::kPcp, 7777, 400);
  s = {};
  s.pmp = true;
  Ask("NAT-PMP", s, MapResult::kOpen, MapWay::kNatPmp, 4000, 700);
  s = {};
  s.upnp = true;
  Ask("UPnP", s, MapResult::kOpen, MapWay::kUpnp, 4000, 1000);
  s.chunked = true;
  s.answer_ms = 200;
  s.taken = 1;
  s.control = "http://127.20.6.254:15000/ctl/IPConn";
  Ask("UPnP, slow, in chunks, the port taken", s, MapResult::kOpen, MapWay::kUpnp, 0, 2400);
  s = {};
  s.upnp = s.only_for_good = true;
  Ask("UPnP that opens only for good", s, MapResult::kRefused, MapWay::kNone, 0, 8300);
  s = {};
  s.upnp = s.pcp = s.pmp = s.refuse = true;
  Ask("a router that says no", s, MapResult::kRefused, MapWay::kNone, 0, 8300);
  s = {};
  s.pcp = true;
  s.outside = 0x64400007;
  Ask("behind a provider's NAT", s, MapResult::kBehindOther, MapWay::kPcp, 0, 400);
  s = {};
  s.upnp = true;
  s.control = "http://192.0.2.55/ctl/IPConn";
  Ask("a description that points elsewhere", s, MapResult::kNoAnswer, MapWay::kNone, 0, 8300);

  // Renewed at half its time, closed in time when the program ends.
  s = {};
  s.pcp = true;
  s.ip = 0x7F14FAFE;
  s.outside = 0x08080404;
  s.lifetime_s = 2;  // taken as 60 s at least, so a mad router isn't asked every moment
  fake::Router router(s);
  router.Start();
  RouterPort::Options o;
  o.gateway = s.ip;
  o.local_ip = 0x7F14FA01;
  o.pcp_port = fake::kPcpPort;
  o.ssdp_port = fake::kSsdpPort;
  o.multicast = false;
  std::optional<RouterPort> port(std::in_place, o, uint16_t(4000));
  Wait(*port, 2000);
  std::this_thread::sleep_for(std::chrono::milliseconds(2500));
  Check(router.opened() <= 2, "a router that grants two seconds isn't asked over and over");
  const auto closing = std::chrono::steady_clock::now();
  port.reset();
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - closing).count();
  Check(ms < 600, "closing took " + std::to_string(ms) + " ms");
}

// A router and who asks it, for the cases about what stays open afterwards.
struct Asker {
  fake::Router router;
  RouterPort::Options o;
  std::optional<RouterPort> port;

  static fake::RouterSetup Placed(fake::RouterSetup s) {
    s.ip = 0x7F140000 | uint32_t(next_router++) << 8 | 254;
    s.outside = 0x08080404;
    // The saved rules' addresses are given as the last number only: this home's network is known only here.
    for (auto& [outside, to] : s.saved) to.ip |= s.ip & 0xFFFFFF00;
    return s;
  }
  explicit Asker(const fake::RouterSetup& s) : router(Placed(s)) {
    o.gateway = 0x7F140000 | uint32_t(next_router - 1) << 8 | 254;
    o.local_ip = (o.gateway & 0xFFFFFF00) | 1;
    o.pcp_port = fake::kPcpPort;
    o.ssdp_port = fake::kSsdpPort;
    o.multicast = false;
    router.Start();
  }
  RouterMapping Ask(int ms) {
    port.emplace(o, uint16_t(4000));
    return Wait(*port, ms);
  }
  int64_t Close() {  // how long it took
    const auto start = std::chrono::steady_clock::now();
    port.reset();
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  }
  // Everything the router still has to do is done.
  std::map<uint16_t, Endpoint> Left() {
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    return router.open_ports();
  }
  Endpoint Pc(uint32_t last, uint16_t at) const { return {(o.gateway & 0xFFFFFF00) | last, at}; }
};

// Nothing stays open that was asked for, whichever answer got lost.
void Closing() {
  {
    Asker a({.pcp = true, .upnp = true, .outside_port = 7777, .pcp_silent = true});
    const auto got = a.Ask(5000);
    const auto both = a.router.open_ports();
    const auto ms = a.Close();
    Check(got.way == MapWay::kUpnp && both.size() == 2 && a.Left().empty(), "UPnP was first, PCP opened one without saying so: both closed");
    Check(ms < 700, "in " + std::to_string(ms) + " ms");
  }
  {
    Asker a({.pcp = true, .pmp = true, .outside_port = 7777, .pmp_outside_port = 7778, .pcp_late_ms = 900});
    const auto got = a.Ask(5000);
    const auto both = a.router.open_ports();
    a.Close();
    Check(got.way != MapWay::kNone && both.size() == 2 && a.Left().empty(), "PCP answered after NAT-PMP was asked: both closed");
  }
  for (const int slow : {150, 420}) {
    Asker a({.upnp = true, .add_ms = slow});
    a.port.emplace(a.o, uint16_t(4000));
    for (int i = 0; i < 400 && !a.router.adding(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const bool during = a.router.adding();
    const auto ms = a.Close();
    std::this_thread::sleep_for(std::chrono::milliseconds(slow));
    Check(during && a.router.opened() == 1 && a.Left().empty(),
          "cancelled while UPnP opens the port (" + std::to_string(slow) + " ms): closed");
    Check(ms < 800, "in " + std::to_string(ms) + " ms");
  }
  {
    Asker a({.upnp = true, .add_silent = true});
    a.Ask(3000);
    const auto open = a.router.open_ports();
    a.Close();
    Check(open.size() == 1 && a.Left().empty(), "UPnP opened the port and never answered: closed");
  }
}

// Nothing may stay open for good if this program is killed: such a port is closed at once, not at the end.
void ForGood() {
  for (const int kind : {0, 1, 2, 3}) {
    const char* const names[] = {"UPnP says ten minutes and keeps it for good", "UPnP that doesn't say for how long",
                                 "PCP that grants a day", "NAT-PMP that grants a day"};
    fake::RouterSetup s;
    s.upnp = kind < 2;
    s.pcp = kind == 2;
    s.pmp = kind == 3;
    s.keeps_for_good = kind == 0;
    s.hides_lease = kind == 1;
    s.least_s = kind < 2 ? 0 : 86400;
    Asker a(s);
    const auto got = a.Ask(9000);
    const bool was = a.router.opened() > 0, left = !a.router.open_ports().empty();
    Check(got.result == MapResult::kRefused && was && !left, std::string(names[kind]) + ": refused, closed at once");
    a.Close();
    Check(a.Left().empty(), "and nothing left at the end");
  }
}

// The router took the rule and doesn't show it as this PC's: it isn't known to end then, and it isn't another PC's either.
void Unreadable() {
  for (const bool name : {true, false}) {
    Asker a({.upnp = true, .names_pc = name, .hides_port = !name});
    const auto got = a.Ask(9000);
    Check(got.result == MapResult::kRefused && a.router.opened() == 1 && a.router.open_ports().empty(),
          std::string("UPnP shows the new rule ") + (name ? "with a name for the PC" : "without its port") + ": refused, closed at once");
    a.Close();
    Check(a.Left().empty(), "and nothing left at the end");
  }
}

// UPnP saw the port open, then PCP's or NAT-PMP's answer says: for a day. Closed, and not called open.
void LateAndLong() {
  for (const bool pcp : {true, false}) {
    Asker a({.pcp = pcp, .pmp = !pcp, .upnp = true, .pcp_late_ms = 500, .least_s = 86400, .pmp_late_ms = 500, .ssdp_late_ms = 200});
    const auto got = a.Ask(9000);
    const auto now = a.Left();
    Check(got.result == MapResult::kRefused && a.router.opened() > 0 && a.router.most_open() == 1 && now.empty(),
          std::string("UPnP saw it open, ") + (pcp ? "PCP" : "NAT-PMP") + " grants a day: refused, closed");
    a.Close();
    Check(a.Left().empty(), "and nothing left at the end");
  }
}

// The time a renewal grants counts as well.
void RenewedForLong() {
  for (const bool pcp : {true, false}) {
    Asker a({.pcp = pcp, .pmp = !pcp, .least_later_s = 86400});
    a.o.lifetime_s = 2;
    a.o.least_lifetime_s = 1;
    const auto got = a.Ask(5000);
    std::this_thread::sleep_for(std::chrono::milliseconds(1800));
    const bool renewed = a.router.opened() > 1, open = !a.router.open_ports().empty();
    const auto then = a.port->mapping();
    Check(got.result == MapResult::kOpen && renewed && !open && then.result == MapResult::kRefused,
          std::string(pcp ? "PCP" : "NAT-PMP") + " renews for a day: closed, no longer called open");
    a.Close();
    Check(a.Left().empty(), "and nothing left at the end");
  }
}

// PCP opened the port and its answer isn't there yet when UPnP looks: one port, not a second one beside it.
void OnePort() {
  for (const int kind : {0, 1, 2}) {
    const char* const names[] = {"PCP answers late", "PCP never answers", "a rule for exactly this port from before"};
    fake::RouterSetup s;
    s.upnp = true;
    s.pcp = kind < 2;
    s.pcp_late_ms = kind == 0 ? 300 : 0;
    s.pcp_silent = kind == 1;
    if (kind == 2) s.saved[4000] = Endpoint{1, 4000};
    Asker a(s);
    const auto got = a.Ask(5000);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    Check(got.result == MapResult::kOpen && got.outside.port == 4000 && a.router.most_open() <= 1 && a.router.open_ports().size() == 1,
          std::string(names[kind]) + ", UPnP sees the port open: it stays the only one");
    a.Close();
    Check(a.Left().size() == (kind == 2 ? 1u : 0u), kind == 2 ? "and it stays, it wasn't ours" : "and is closed at the end");
  }
}

// Whether the way out is a VPN's (net/own_route.h), for cards as Windows describes them.
void Vpn() {
  const uint32_t home = 0xC0A80001, office = 0x0A010001;
  const RouteCard cable{.hardware = true, .prefix = 24, .gateway = home};
  Check(!IsVpnCard(cable), "a cable or Wi-Fi card is no VPN");
  Check(!IsVpnCard({.hardware = true, .prefix = 24, .gateway = home, .hardware_router = true}), "nor with a second one beside it");
  Check(!IsVpnCard({.prefix = 24, .gateway = home}), "nor a virtual switch that took the card's address over");
  Check(IsVpnCard({.prefix = 24, .gateway = office, .hardware_router = true}), "a company VPN that looks like a normal card is one");
  Check(IsVpnCard({.prefix = 32, .gateway = office}) && IsVpnCard({.prefix = 24}), "one far end, or no router: a VPN");
  Check(IsVpnCard({.kind_vpn = true, .hardware = true, .prefix = 24, .gateway = home}), "and what calls itself one");
}

// What others have on the router stays theirs.
void Others() {
  for (const uint32_t pc : {77u, 1u}) {
    Asker a({.upnp = true, .saved = {{uint16_t(4000), Endpoint{pc, 9999}}}});
    const auto got = a.Ask(5000);
    const auto now = a.router.open_ports();
    const bool kept = now.count(4000) && now.at(4000) == a.Pc(pc, 9999);
    a.Close();
    const auto left = a.Left();
    Check(got.result == MapResult::kOpen && got.outside.port != 4000 && now.size() == 2 && kept && left.size() == 1 && left.count(4000) &&
              left.at(4000) == a.Pc(pc, 9999),
          std::string("a saved rule for ") + (pc == 1 ? "this PC" : "another PC") + " and the port: another port, the rule stays");
  }
  {
    // Renewed after a second, the answer lost, the port another PC's by then: neither closed nor taken back.
    Asker a({.upnp = true, .gives_away = true});
    a.o.lifetime_s = 2;
    a.o.least_lifetime_s = 1;
    const auto got = a.Ask(5000);
    std::this_thread::sleep_for(std::chrono::milliseconds(3500));
    const auto now = a.router.open_ports();
    a.Close();
    const auto left = a.Left();
    Check(got.result == MapResult::kOpen && a.router.opened() == 2 && now.size() == 1 && left.size() == 1 &&
              left.begin()->second == a.Pc(77, 1234),
          "a missed renewal, the port is another PC's: it stays theirs");
  }
}

// Sleeping isn't made up for (net/pace.h).
void Pacing() {
  using namespace std::chrono_literals;
  const auto start = Pace::Clock::now();
  Pace pace(80, 10);
  int sent = 0;
  for (auto t = 0ms; t < 10s; t += 10ms) sent += pace.Due(start + t);
  Check(sent >= 795 && sent <= 805, "80 a second: " + std::to_string(sent) + " in ten");
  const int after = pace.Due(start + 10min);
  Check(after == 10, "after ten minutes asleep " + std::to_string(after) + " at once");
  sent = 0;
  for (auto t = 10ms; t <= 1s; t += 10ms) sent += pace.Due(start + 10min + t);
  Check(sent >= 78 && sent <= 82, "and then the usual pace: " + std::to_string(sent) + " in the next second");
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // in a file too: where it stopped, should it hang
  StartSockets();
  PcpAndPmp();
  Texts();
  Stun();
  Damage();
  Asking();
  Closing();
  ForGood();
  Unreadable();
  LateAndLong();
  RenewedForLong();
  OnePort();
  Vpn();
  Others();
  Pacing();
  const auto route = RouteToInternet();  // only asked of the system; its addresses stay unsaid
  std::printf("     route to the internet: %s%s\n", route ? "yes" : "none", route && route->vpn ? ", over a VPN" : "");
  std::printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
