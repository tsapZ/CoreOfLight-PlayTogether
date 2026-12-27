// connect_test: do two players find each other? Two real connections (libdatachannel with this program's libjuice), codes
// made and read as the program does, and between them two home routers of every kind (test/nat_world.h), on loopback only.
// "old" is a player with the add-on as it was before net/connect_help.h, "new" one with it.
//
//   connect_test            all of it, about a minute and a half (the cases run side by side)
//   connect_test --quick    without the cases that have to run into the end of a connection's minute
//   connect_test --only=<text>   the cases with this in their name
//
// Exit code 0 when all pass.
#include <rtc/rtc.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <netdb.h>
#include <sys/resource.h>
#endif

#include "codes.h"
#include "nat_world.h"
#include "net/connect_help.h"

using namespace coop::net;
using fake::Home;
using fake::LetsIn;
using fake::Ports;
using Clock = std::chrono::steady_clock;

namespace {

std::atomic<int> failures{0};
std::mutex print_mutex;

void Check(bool ok, const std::string& what, const std::string& more = {}) {
  std::lock_guard lock(print_mutex);
  std::printf("%s %s\n%s", ok ? "ok  " : "FAIL", what.c_str(), more.c_str());
  std::fflush(stdout);
  if (!ok) ++failures;
}

// A home network's own addresses mean nothing to the other home: they become one that nobody has.
std::string ForAnotherHome(const std::string& sdp, uint32_t inside) {
  const std::string own = " " + IpText(inside) + " ", nobody = " 127.255.7.7 ";
  std::string out = sdp;
  for (size_t at; (at = out.find(own)) != std::string::npos;) out.replace(at, own.size(), nobody);
  return out;
}

struct Player {
  std::shared_ptr<rtc::PeerConnection> pc;
  std::unique_ptr<ConnectHelp> help;
  std::shared_ptr<rtc::DataChannel> channel;
  std::promise<void> gathered, opened, failed;
  std::future<void> gathered_done = gathered.get_future(), opened_done = opened.get_future(), failed_done = failed.get_future();
  std::atomic<bool> gathered_set{false}, opened_set{false}, failed_set{false};
  std::atomic<int> got{0};
  std::string lines, other_code;
  std::mutex mutex;
  uint32_t inside = 0;

  void Hold(std::shared_ptr<rtc::DataChannel> c) {
    channel = c;
    c->onOpen([this] {
      if (help) help->Connected();
      if (!opened_set.exchange(true)) opened.set_value();
    });
    c->onMessage([this](rtc::binary) { ++got; }, [](rtc::string) {});
  }

  Player(const fake::World& world, int i, bool with_help, bool dead_stun = false) : inside(world.inside(i)) {
    if (with_help) {
      ConnectHelp::Options o;
      o.stun = world.server(0);
      o.stun_more = {world.server(1)};
      o.bind = IpText(inside);
      o.test_loopback = true;
      // A strict home's ports, as many as this PC has sockets for them.
      o.test_low = world.home(1 - i).low;
      o.test_high = uint16_t(world.home(1 - i).low + world.home(1 - i).count * world.home(1 - i).apart - 1);
      o.router = world.router(i) != nullptr;
      if (o.router) {
        RouterPort::Options r;
        r.gateway = (inside & 0xFFFFFF00) | 254;
        r.local_ip = inside;
        r.pcp_port = fake::kPcpPort;
        r.ssdp_port = fake::kSsdpPort;
        r.multicast = false;
        r.any_ip_is_internet = true;
        o.test_router = r;
      }
      o.say = [this](const std::string& line) {
        std::lock_guard lock(mutex);
        lines += "     " + line + "\n";
      };
      help = std::make_unique<ConnectHelp>(o);
    }
    rtc::Configuration config;
    config.iceServers.emplace_back("stun:" + (dead_stun ? "127.255.7.8:9" : world.server(0)));
    config.bindAddress = IpText(inside);
    pc = std::make_shared<rtc::PeerConnection>(config);
    pc->onLocalCandidate([this](rtc::Candidate c) {
      if (help) help->LocalCandidate(std::string(c));
    });
    pc->onGatheringStateChange([this](rtc::PeerConnection::GatheringState state) {
      if (state == rtc::PeerConnection::GatheringState::Complete && !gathered_set.exchange(true)) gathered.set_value();
    });
    pc->onStateChange([this](rtc::PeerConnection::State state) {
      if ((state == rtc::PeerConnection::State::Failed || state == rtc::PeerConnection::State::Closed) && !failed_set.exchange(true)) {
        failed.set_value();
      }
    });
    pc->onDataChannel([this](std::shared_ptr<rtc::DataChannel> c) { Hold(c); });
  }
  ~Player() {
    if (channel) channel->resetCallbacks();
    pc->resetCallbacks();
    pc->close();
    help.reset();
  }

  std::string Code(coop::CodeKind kind) {
    if (help) {
      help->WaitForCode(gathered_done);
    } else {
      gathered_done.wait();
    }
    std::string sdp(*pc->localDescription());
    if (help) sdp = help->Improve(sdp);
    return coop::EncodeCode(kind, ForAnotherHome(sdp, inside));
  }
  std::string said() {
    std::lock_guard lock(mutex);
    return lines;
  }
};

struct Case {
  std::string name;
  Home host, guest;
  bool host_new = true, guest_new = true;
  bool expect = true;
  int within_s = 20;       // when it is expected to connect
  int paste_s = 0;         // the host's friend takes that long to send the reply back
  int join_paste_s = 0;    // and that long to paste the join code
  const char* why = nullptr;  // a new side's reason afterwards, when it fails
  const char* host_says = nullptr;   // a word its lines have to have
  const char* guest_says = nullptr;
  int most_refused = 0;       // packets the host's router had to refuse until the reply was pasted, at most (0: any number)
};

void Run(int number, const Case& c) {
  std::ostringstream more;
  bool ok = true;
  {
    fake::World world(number, c.host, c.guest);
    Player host(world, 0, c.host_new), guest(world, 1, c.guest_new);
    host.Hold(host.pc->createDataChannel("test"));
    const auto begin = Clock::now();
    const std::string join = host.Code(coop::CodeKind::kJoin);
    const auto join_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begin).count();
    std::this_thread::sleep_for(std::chrono::seconds(c.join_paste_s));
    const auto offer = coop::DecodeCode(coop::CodeKind::kJoin, join);
    if (!offer) {
      Check(false, c.name + ": the join code");
      return;
    }
    guest.pc->setRemoteDescription(rtc::Description(*offer, rtc::Description::Type::Offer));
    const std::string reply = guest.Code(coop::CodeKind::kReply);
    if (guest.help) guest.help->Begin(*offer);
    std::this_thread::sleep_for(std::chrono::seconds(c.paste_s));
    const int refused = world.dropped();
    const auto answer = coop::DecodeCode(coop::CodeKind::kReply, reply);
    if (!answer) {
      Check(false, c.name + ": the reply code");
      return;
    }
    host.pc->setRemoteDescription(rtc::Description(*answer, rtc::Description::Type::Answer));
    if (host.help) host.help->Begin(*answer);
    const auto start = Clock::now();
    const auto limit = std::chrono::seconds(c.expect ? c.within_s + 15 : 75);
    const bool connected = host.opened_done.wait_for(limit) == std::future_status::ready &&
                           guest.opened_done.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
    ok = connected == c.expect && (!connected || seconds <= c.within_s);
    if (c.most_refused) {
      ok = ok && refused <= c.most_refused;
      more << "     the routers refused " << refused << " packets before the reply was pasted\n";
    }
    more << "     join code after " << join_ms << " ms, " << (connected ? "connected after " : "no connection after ") << seconds << " s\n";
    if (connected) {
      // It carries data both ways: as much as a picture stream's second, and it goes on.
      rtc::binary packet(1000);
      for (int i = 0; i < 300; ++i) {
        host.channel->send(packet);
        guest.channel->send(packet);
        if (i % 20 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      for (int i = 0; i < 200 && (host.got < 300 || guest.got < 300); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
      if (host.got != 300 || guest.got != 300) {
        ok = false;
        more << "     data: the host got " << host.got << ", the guest " << guest.got << " of 300\n";
      }
      rtc::Candidate local, remote;
      if (host.pc->getSelectedCandidatePair(&local, &remote)) more << "     host over " << local << " to " << remote << "\n";
    } else {
      for (Player* p : {&host, &guest}) {
        if (!p->help) continue;
        p->help->Failed();
        if (c.why && p->said().find(std::string("why=") + c.why) == std::string::npos) {
          ok = false;
          more << "     expected why=" << c.why << "\n";
        }
      }
    }
    if (c.host_new) more << "     host:\n" << host.said();
    if (c.guest_new) more << "     guest:\n" << guest.said();
    for (const auto& [p, word] : {std::pair(&host, c.host_says), {&guest, c.guest_says}}) {
      if (word && p->said().find(word) == std::string::npos) {
        ok = false;
        more << "     expected " << word << "\n";
      }
    }
    // No address in what goes into a report.
    for (Player* p : {&host, &guest}) {
      if (p->said().find("127.") != std::string::npos) {
        ok = false;
        more << "     an address was said\n";
      }
    }
    // The world has to see the ports closed again.
    host.help.reset();
    guest.help.reset();
    for (int i = 0; i < 2; ++i) {
      for (int k = 0; world.router(i) && k < 40 && !world.router(i)->open_ports().empty(); ++k) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      if (world.router(i) && !world.router(i)->open_ports().empty()) {
        ok = false;
        more << "     a router port stayed open\n";
      }
    }
  }
  Check(ok, c.name, more.str());
}

void Texts() {
  const std::string sdp =
      "v=0\r\nm=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\na=candidate:1 1 UDP 5 192.168.1.5 5000 typ host\r\n"
      "a=candidate:2 1 UDP 4 81.2.3.4 6000 typ srflx raddr 0.0.0.0 rport 0\r\na=end-of-candidates\r\n";
  const FriendNet plain = ReadFriend(sdp);
  Check(!plain.strict && !plain.mapped && plain.seen.size() == 1 && !plain.v6, "a normal router's code says so");
  const FriendNet mapped = ReadFriend(WithCandidate(sdp, "81.2.3.4", 7000, "srflx", true));
  Check(mapped.mapped && mapped.mapped->port == 7000 && !mapped.strict, "an opened port stands in front and is known as one");
  const FriendNet strict = ReadFriend(WithCandidate(sdp, "81.2.3.4", 6001, "srflx", false));
  Check(strict.strict && !strict.mapped && strict.seen.size() == 2, "a strict router's second port stands behind");
  const FriendNet two = ReadFriend(WithCandidate(sdp, "81.2.3.5", 7000, "srflx", true));
  Check(!two.mapped && two.seen.size() == 1, "a made-up code with two addresses: one of them is left");
  const FriendNet three = ReadFriend(WithCandidate(sdp, "81.2.3.5", 6001, "srflx", false));
  Check(!three.strict && three.seen.size() == 1, "also behind the first");
  const FriendNet hosts = ReadFriend("a=candidate:1 1 UDP 4 81.2.3.4 6000 typ srflx\r\na=candidate:1 1 UDP 5 81.2.3.5 5000 typ host\r\n");
  Check(!hosts.mapped || hosts.seen.empty() || hosts.mapped->ip == hosts.seen[0].ip, "or among the PC's own");
  const FriendNet six = ReadFriend(WithCandidate(sdp, "2a02:8071::5", 5000, "host", false));
  Check(six.v6 && !six.strict, "IPv6 is known");
  Check(!ReadFriend("a=candidate:1 1 UDP 5 fe80::5 5000 typ host\r\na=candidate:1 1 UDP 5 fd00::5 5000 typ host\r\n").v6, "a home's own IPv6 is none");
  Check(ReadFriend("a=candidate:1 1 UDP 5 26.1.2.3 5000 typ host\r\n" + sdp).seen.size() == 1, "a VPN card's address is no strict router");
  Check(ReadFriend("a=candidate:\r\na=candidate:1 1 UDP\r\na=candidate:1 1 UDP 5 1.2.3.4 99999 typ srflx\r\na=candidate:1 1 TCP 5 1.2.3.4 9 typ srflx\r\n")
            .seen.empty(),
        "malformed addresses in a code are left out");

  // Through a code: the order and the kinds stay.
  std::string whole;
  {
    auto pc = std::make_shared<rtc::PeerConnection>(rtc::Configuration());
    auto dc = pc->createDataChannel("x");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    whole = std::string(*pc->localDescription());
  }
  std::string own = WithCandidate(WithCandidate(whole, "81.2.3.4", 6001, "srflx", false), "81.2.3.4", 6000, "srflx", false);
  own = WithCandidate(own, "81.2.3.4", 7000, "srflx", true);
  const std::string code = coop::EncodeCode(coop::CodeKind::kJoin, own);
  const auto back = coop::DecodeCode(coop::CodeKind::kJoin, code);
  Check(code.starts_with("SKJ3."), "the code stays short and readable for an older add-on");
  const FriendNet read = back ? ReadFriend(*back) : FriendNet{};
  Check(read.mapped && read.mapped->port == 7000 && read.strict && read.seen.size() == 2, "and says the same after the way through a code");
}

// How many guesses until one of the friend's doors is met: the real numbers, 64512 ports and 200 doors.
void Odds() {
  std::mt19937 random(5);
  for (const bool block : {false, true}) {
    int within_5 = 0, within_30 = 0;
    constexpr int kTries = 4000;
    for (int t = 0; t < kTries; ++t) {
      // Doors anywhere, or in the block of 2000 ports a provider gives a home.
      const int base = block ? 1024 + int(random() % 62000) : 1024, size = block ? 2000 : 64512;
      std::set<uint16_t> doors;
      while (doors.size() < 200) doors.insert(uint16_t(base + int(random() % uint32_t(size))));
      const std::vector<uint16_t> seen{uint16_t(base + int(random() % uint32_t(size))), uint16_t(base + int(random() % uint32_t(size)))};
      PortGuess guess(seen, true, random());
      int n = 0;
      while (n < 60 * ConnectHelp::kGuessesPerSecond && !doors.count(guess.Next())) ++n;
      within_5 += n < 5 * ConnectHelp::kGuessesPerSecond;
      within_30 += n < 30 * ConnectHelp::kGuessesPerSecond;
    }
    const double five = 100.0 * within_5 / kTries, thirty = 100.0 * within_30 / kTries;
    Check(block ? five > 95 : five > 45 && thirty > 97, std::string("the odds, ports ") + (block ? "in a provider's block" : "anywhere") +
                                                            ": " + std::to_string(five) + " % within 5 s, " + std::to_string(thirty) + " % within 30 s");
  }
  // Next to a port that was seen: a router that hands them out in order.
  PortGuess near_by({5000}, false, 1);
  std::set<uint16_t> first;
  for (int i = 0; i < 512; ++i) first.insert(near_by.Next());
  Check(first.size() == 128 && *first.begin() == 4936 && *first.rbegin() == 5064, "an unknown router: the 64 ports to either side");
}

// A home whose IPv6 leads nowhere: the STUN server's name has two addresses and only the IPv4 one answers. Here the name is
// "localhost", with a socket at ::1 that never says anything.
void BrokenIpv6() {
  constexpr uint16_t kPort = 23999;
  const Socket silent = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP), server = OpenUdp({0x7F000001, kPort});
  sockaddr_in6 at{};
  at.sin6_family = AF_INET6;
  at.sin6_port = htons(kPort);
  at.sin6_addr.s6_addr[15] = 1;
  addrinfo hints{}, *found = nullptr;
  hints.ai_socktype = SOCK_DGRAM;
  bool four = false, six = false;
  if (getaddrinfo("localhost", nullptr, &hints, &found) == 0) {
    for (const addrinfo* one = found; one; one = one->ai_next) (one->ai_family == AF_INET6 ? six : four) = true;
    freeaddrinfo(found);
  }
  if (!four || !six || silent == kNoSocket || server == kNoSocket ||
      bind(silent, reinterpret_cast<const sockaddr*>(&at), sizeof at) != 0) {
    std::printf("     this PC's localhost has no two addresses: the broken IPv6 case is left out\n");
    if (silent != kNoSocket) CloseSocket(silent);
    if (server != kNoSocket) CloseSocket(server);
    return;
  }
  std::atomic<bool> stop{false};
  std::thread answers([&] {
    while (!stop) {
      uint8_t data[600];
      Endpoint from;
      if (ReceiveFrom(server, data, sizeof data, &from) < 20) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        continue;
      }
      StunId id;
      std::copy(data + 8, data + 20, id.begin());
      auto head = StunHeader(kStunAnswer, id);
      head[3] = 12;
      std::vector<uint8_t> answer(head.begin(), head.end());
      for (const int b : {0, 0x20, 0, 8, 0, 1, 0x2E, 0xB2, 0x29, 0x1A, 0xA0, 0x46}) answer.push_back(uint8_t(b));  // 8.8.4.4:4000
      SendTo(server, from, answer.data(), answer.size());
    }
  });
  {
    ConnectHelp::Options o;
    o.router = false;
    ConnectHelp help(o);
    std::promise<void> gathered;
    std::future<void> done = gathered.get_future();
    rtc::Configuration config;
    config.iceServers.emplace_back("stun:localhost:" + std::to_string(kPort));
    rtc::PeerConnection pc(config);
    pc.onLocalCandidate([&](rtc::Candidate c) { help.LocalCandidate(std::string(c)); });
    pc.onGatheringStateChange([&](rtc::PeerConnection::GatheringState state) {
      if (state == rtc::PeerConnection::GatheringState::Complete) gathered.set_value();
    });
    const auto begin = Clock::now();
    const auto channel = pc.createDataChannel("test");
    help.WaitForCode(done);
    const double seconds = std::chrono::duration<double>(Clock::now() - begin).count();
    const bool waiting = done.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
    const size_t seen = ReadFriend(help.Improve(std::string(*pc.localDescription()))).seen.size();
    pc.resetCallbacks();
    pc.close();
    Check(seconds < 3.5 && waiting && seen == 1, "broken IPv6: the code after " + std::to_string(seconds) + " s with " + std::to_string(seen) +
                                                     " public address, the lookup still " + (waiting ? "waiting" : "done"));
  }
  stop = true;
  answers.join();
  CloseSocket(silent);
  CloseSocket(server);
}

}  // namespace

int main(int argc, char** argv) {
  const std::string arg = argc > 1 ? argv[1] : "";
  const bool quick = arg == "--quick", one = arg.starts_with("--only=");
#ifndef _WIN32
  rlimit files{};
  getrlimit(RLIMIT_NOFILE, &files);
  files.rlim_cur = files.rlim_max;
  setrlimit(RLIMIT_NOFILE, &files);
#endif
  StartSockets();
  rtc::InitLogger(rtc::LogLevel::None);
  Texts();
  Odds();

  const Home normal;
  Home strict;
  strict.ports = Ports::kRandom;
  strict.count = 900;
  Home in_order = strict;
  in_order.ports = Ports::kInOrder;
  const auto with = [](Home h, auto change) {
    change(h);
    return h;
  };
  const auto upnp = [](Home& h) { h.router = fake::RouterSetup{.upnp = true}; };
  const auto pcp = [](Home& h) { h.router = fake::RouterSetup{.pcp = true, .outside_port = 26001}; };
  const auto pmp = [](Home& h) { h.router = fake::RouterSetup{.pmp = true}; };
  const auto firewall = [](Home& h) { h.firewall = true; };

  std::vector<Case> cases;
  const auto add = [&](Case c) { cases.push_back(std::move(c)); };
  // What worked before has to go on working, old with old, old with new and new with old.
  for (const auto& [h, g] : {std::pair(true, true), {true, false}, {false, true}, {false, false}}) {
    const std::string who = std::string(h ? "new" : "old") + " host, " + (g ? "new" : "old") + " guest: ";
    add({.name = who + "normal and normal", .host = normal, .guest = normal, .host_new = h, .guest_new = g, .within_s = 5});
    add({.name = who + "strict and one that lets an address in", .host = strict, .guest = with(normal, [](Home& x) { x.lets_in = LetsIn::kAddress; }),
         .host_new = h, .guest_new = g, .within_s = 8});
  }
  add({.name = "normal and normal, both with a firewall", .host = with(normal, firewall), .guest = with(normal, firewall), .within_s = 5});
  // One strict router: the case that failed.
  add({.name = "strict host, normal guest", .host = strict, .guest = normal});
  add({.name = "normal host, strict guest", .host = normal, .guest = strict});
  add({.name = "strict host, normal guest, both with a firewall", .host = with(strict, firewall), .guest = with(normal, firewall)});
  add({.name = "normal host, strict guest, both with a firewall", .host = with(normal, firewall), .guest = with(strict, firewall)});
  add({.name = "normal and normal, the host pastes after 15 s", .host = normal, .guest = normal, .within_s = 6, .paste_s = 15, .most_refused = 90});
  add({.name = "strict guest, the host pastes after 25 s", .host = normal, .guest = strict, .paste_s = 25});
  add({.name = "strict host, pastes after 25 s", .host = strict, .guest = normal, .paste_s = 25});
  // Only one side is new: ports in order are found beside the one that was seen.
  add({.name = "new host, old guest behind a router that counts up", .host = normal, .guest = in_order, .guest_new = false, .within_s = 25});
  add({.name = "old host behind a router that counts up, new guest", .host = in_order, .guest = normal, .host_new = false, .within_s = 25});
  // An opened port, by each of the three ways; an old friend takes it too.
  add({.name = "host with UPnP, strict old guest", .host = with(normal, upnp), .guest = strict, .guest_new = false, .within_s = 2, .host_says = "map=upnp"});
  add({.name = "host with PCP on another port, strict old guest", .host = with(normal, pcp), .guest = strict, .guest_new = false, .within_s = 2, .host_says = "map=pcp"});
  add({.name = "guest with NAT-PMP, strict old host", .host = strict, .guest = with(normal, pmp), .host_new = false, .within_s = 2, .guest_says = "map=natpmp"});
  add({.name = "strict host with UPnP, strict old guest", .host = with(strict, upnp), .guest = strict, .guest_new = false, .within_s = 2, .host_says = "map=upnp"});
  add({.name = "strict host, strict guest with NAT-PMP", .host = strict, .guest = with(strict, pmp)});
  add({.name = "host behind two routers, the inner one with UPnP", .host = with(normal, [](Home& h) { h.router = fake::RouterSetup{.outside = 0x0A000007, .upnp = true}; }),
       .guest = normal, .within_s = 5, .host_says = "map=second_router"});
  add({.name = "strict host with UPnP and a firewall, strict guest with a firewall", .host = with(with(strict, upnp), firewall),
       .guest = with(strict, firewall), .within_s = 30, .host_says = "map=upnp"});
  if (!quick) {
    add({.name = "old host, old guest: normal and strict (the players' case)", .host = normal, .guest = strict, .host_new = false, .guest_new = false, .expect = false});
    add({.name = "strict and strict, no port to open", .host = strict, .guest = strict, .expect = false, .why = "both_strict", .host_says = "srflx=2"});
    // The router's port is open, but a firewall on the PC itself lets in only who was written to: nobody can write to an old
    // strict friend's port, which isn't known (README). Its ports are 70 apart, over 42,000: the host tries the 64 to either
    // side of the one it knows, and with 900 in a row it met the right one by luck in one run of seven.
    add({.name = "host with UPnP and a firewall, strict old guest", .host = with(with(normal, upnp), firewall),
         .guest = with(strict, [](Home& h) { h.count = 600, h.apart = 70; }), .guest_new = false, .expect = false, .why = "no_answer", .host_says = "map=upnp"});
    add({.name = "a guest whose network lets no UDP out", .host = normal, .guest = with(normal, [](Home& h) { h.udp_blocked = true; }), .expect = false});
    // The host's code waits 50 s, its router forgets an unused port after 20.
    const Home forgets = with(normal, [](Home& h) { h.forgets_s = 20; });
    add({.name = "the join code waits 50 s, routers forget after 20", .host = forgets, .guest = forgets, .within_s = 6, .join_paste_s = 50});
    add({.name = "and the reply code 40 s", .host = forgets, .guest = forgets, .within_s = 8, .paste_s = 40});
  }

  if (one) std::erase_if(cases, [&](const Case& c) { return c.name.find(arg.substr(7)) == std::string::npos; });
  std::vector<std::thread> threads;
  int number = 21;  // 127.20.x.x is router_port_test's
  for (const Case& c : cases) {
    threads.emplace_back([&c, n = number++] { Run(n, c); });
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
  }
  for (auto& t : threads) t.join();

  // libjuice waits up to 23.5 s for a STUN address that never answers; the code doesn't any more.
  {
    fake::World world(number++, normal, normal);
    Player host(world, 0, true, true);
    host.Hold(host.pc->createDataChannel("test"));
    const auto begin = Clock::now();
    const std::string code = host.Code(coop::CodeKind::kJoin);
    const double seconds = std::chrono::duration<double>(Clock::now() - begin).count();
    Check(seconds < 9 && code.starts_with("SKJ3."), "no STUN server answers: the code after " + std::to_string(seconds) + " s", host.said());
  }
  BrokenIpv6();
  std::printf("%s\n", failures ? "FAILED" : "all passed");
  std::fflush(stdout);
  return failures ? 1 : 0;
}
