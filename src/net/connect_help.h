// What makes two players' PCs find each other more often, around the connection libdatachannel makes (2026-12-24). Nobody's
// server is in it beyond the address lookup (STUN) that was there before. In the order a session goes:
//
// 1. Before the code goes out: ask the router for a port (net/router_port.h) and look what kind of router it is
//    (net/nat_probe.h). Both run beside libjuice's own gathering, and the code never waits longer than kCodeWait for them.
// 2. The code: the router's port goes in as one more address, in front of the others; a strict router's second port goes
//    in behind them. An older add-on reads both as addresses to try, a newer one also reads what they say (FriendNet).
// 3. Both codes known and no connection after three seconds: this side sends single packets to ports of the friend's
//    router that may be open (a strict router's other ports), or, behind a strict router itself, opens side
//    doors (net/side_doors.h). Nothing of that starts between players who connect the normal way.
// 4. At the end one line says what kind of network it was and what was tried, never an address (NET lines, session_line.h).
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "net/nat_probe.h"
#include "net/router_port.h"

namespace coop::net {

struct SdpCandidate {
  std::string type;  // host, srflx, prflx, relay
  bool v6 = false;
  Endpoint v4;          // of an IPv4 one
  std::string address;  // as it stands there
};
std::vector<SdpCandidate> SdpCandidates(const std::string& sdp);

// The description with one more address of this PC's, as srflx (how the internet sees it) in front of the others or behind.
std::string WithCandidate(const std::string& sdp, const std::string& address, uint16_t port, const char* type, bool in_front);

// What a code tells about the friend's network.
struct FriendNet {
  std::optional<Endpoint> mapped;  // a port its router keeps open for it (in front of its own addresses)
  std::vector<Endpoint> seen;      // what the STUN servers saw: one, two of them behind a strict router
  bool strict = false;
  bool v6 = false;  // it has an IPv6 address of the internet
};
FriendNet ReadFriend(const std::string& sdp);

// Ports of a strict router worth a guess, one after the other: every fifth one near those that were seen (many routers hand
// out neighbours, and providers give each home a block), the others anywhere. For a router nothing is known about only
// the nearest ones: 64 to either side.
class PortGuess {
 public:
  PortGuess(std::vector<uint16_t> seen, bool strict, uint32_t seed, uint16_t low = 1024, uint16_t high = 65535);
  uint16_t Next();

 private:
  std::vector<uint16_t> seen_;
  bool strict_;
  uint32_t state_;
  uint16_t low_, high_;
  int near_ = 0, count_ = 0;
};

class ConnectHelp {
 public:
  static constexpr std::chrono::milliseconds kCodeWait{2500};
  static constexpr std::chrono::milliseconds kSlowGathering{8000};  // then the code goes out with what there is
  static constexpr int kGuessesPerSecond = 60;
  static constexpr int kQuietGuessesPerSecond = 5;  // towards a friend not known to be behind a strict router

  struct Options {
    std::string stun;                    // "host:port", empty for none
    std::vector<std::string> stun_more;  // others to compare with, only to tell a strict router
    std::string bind;                    // the local address the connection is tied to, empty for any
    bool router = true;                  // ask the router for a port
    bool guess = true;                   // step 3
    std::function<void(const std::string&)> say;  // the NET lines, from any thread
    std::optional<RouterPort::Options> test_router;  // instead of this PC's own
    uint16_t test_low = 1024, test_high = 65535;     // the ports a strict router uses
    bool test_loopback = false;                      // 127.x.x.x is the internet
  };
  explicit ConnectHelp(Options options);
  ~ConnectHelp();
  ConnectHelp(const ConnectHelp&) = delete;
  ConnectHelp& operator=(const ConnectHelp&) = delete;

  // Every address the connection finds for this PC, from its callback ("candidate:..." or "a=candidate:...").
  void LocalCandidate(const std::string& candidate);
  // Waits until the code can go out: `gathered` (libjuice has all addresses), or enough of them in time. False when
  // `cancelled` (asked every 20 ms) said so.
  bool WaitForCode(std::future<void>& gathered, const std::function<bool()>& cancelled = {});
  // This PC's description with what was found out, for the code. Says the first NET line.
  std::string Improve(const std::string& sdp);
  // Both codes are known: `friends` is the friend's description.
  void Begin(const std::string& friends);
  void Connected();  // from any thread, also the connection's callbacks
  // No connection came. Says what was tried, once, and nothing after Connected; call it while the connection still exists.
  void Failed();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace coop::net
