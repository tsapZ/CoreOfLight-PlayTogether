#include "net/connect_help.h"

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>
#include <utility>

#include "net/ice_extra.h"
#include "net/own_route.h"
#include "net/pace.h"
#include "net/side_doors.h"

namespace coop::net {
namespace {

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::milliseconds;

// "candidate:<foundation> <component> <transport> <priority> <address> <port> typ <type> ...", with or without "a=".
std::optional<SdpCandidate> ReadCandidate(std::string line) {
  if (line.rfind("a=", 0) == 0) line.erase(0, 2);
  if (line.rfind("candidate:", 0) != 0) return std::nullopt;
  std::istringstream words(line.substr(10));
  std::string foundation, component, transport, priority, address, typ, type;
  unsigned port = 0;
  if (!(words >> foundation >> component >> transport >> priority >> address >> port >> typ >> type)) return std::nullopt;
  if (typ != "typ" || port == 0 || port > 65535 || (transport != "UDP" && transport != "udp")) return std::nullopt;
  SdpCandidate out;
  out.type = type;
  out.address = address;
  if (const auto ip = ParseIp(address)) {
    out.v4 = {*ip, uint16_t(port)};
  } else {
    in6_addr v6{};
    if (inet_pton(AF_INET6, address.c_str(), &v6) != 1) return std::nullopt;
    out.v6 = true;
    out.v4.port = uint16_t(port);
  }
  return out;
}

bool IsInternetIp6(const std::string& address) {  // 2000::/3
  in6_addr v6{};
  return inet_pton(AF_INET6, address.c_str(), &v6) == 1 && (reinterpret_cast<const uint8_t*>(&v6)[0] & 0xE0) == 0x20;
}

// The IPv6 address this PC sends from. Windows and many Linuxes have two per network card, a lasting one and one that
// changes every day, and send from the latter: with only the lasting one in the code a friend's packets would go where
// this PC's own never opened the router.
std::string OwnIp6() {
  const Socket s = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
  if (s == kNoSocket) return {};
  sockaddr_in6 there{}, own{};
  there.sin6_family = AF_INET6;
  there.sin6_port = htons(9);
  // Any address of the internet will do: a "connected" UDP socket sends nothing, it only gets its own address.
  inet_pton(AF_INET6, "2001:db8::1", &there.sin6_addr);
  SocketLength length = sizeof own;
  std::string out;
  char text[INET6_ADDRSTRLEN] = {};
  if (connect(s, reinterpret_cast<const sockaddr*>(&there), sizeof there) == 0 &&
      getsockname(s, reinterpret_cast<sockaddr*>(&own), &length) == 0 &&
      inet_ntop(AF_INET6, &own.sin6_addr, text, sizeof text) && IsInternetIp6(text)) {
    out = text;
  }
  CloseSocket(s);
  return out;
}

const char* Word(NatKind kind) {
  switch (kind) {
    case NatKind::kNone: return "none";
    case NatKind::kNormal: return "normal";
    case NatKind::kStrict: return "strict";
    default: return "unknown";
  }
}
const char* Word(const RouterMapping& m) {
  switch (m.result) {
    case MapResult::kOpen: return m.way == MapWay::kPcp ? "pcp" : m.way == MapWay::kNatPmp ? "natpmp" : "upnp";
    case MapResult::kRefused: return "refused";
    case MapResult::kBehindOther: return "second_router";
    case MapResult::kSearching: return "late";
    default: return "no";
  }
}
const char* YesNo(bool yes) { return yes ? "yes" : "no"; }

}  // namespace

std::vector<SdpCandidate> SdpCandidates(const std::string& sdp) {
  std::vector<SdpCandidate> out;
  std::istringstream in(sdp);
  for (std::string line; std::getline(in, line);) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (const auto one = ReadCandidate(line)) out.push_back(*one);
  }
  return out;
}

std::string WithCandidate(const std::string& sdp, const std::string& address, uint16_t port, const char* type, bool in_front) {
  const bool host = std::string_view(type) == "host";
  const std::string line = std::string("a=candidate:") + (in_front ? "90" : "91") + " 1 UDP " +
                           std::to_string((host ? 126u : 100u) << 24 | (in_front ? 65535u : 1u) << 8 | 255u) + " " + address + " " +
                           std::to_string(port) + " typ " + type + (host ? "" : " raddr 0.0.0.0 rport 0") + "\r\n";
  // Beside the others: they stand in one place, in the section all the others share.
  size_t at = sdp.find("a=candidate:");
  if (at != std::string::npos && !in_front) {
    at = sdp.rfind("a=candidate:");
    at = sdp.find('\n', at);
    at = at == std::string::npos ? sdp.size() : at + 1;
  }
  if (at == std::string::npos) at = sdp.find("a=end-of-candidates");
  if (at == std::string::npos) at = sdp.size();
  return sdp.substr(0, at) + line + sdp.substr(at);
}

FriendNet ReadFriend(const std::string& sdp) {
  FriendNet out;
  bool host_seen = false;
  const std::vector<SdpCandidate> all = SdpCandidates(sdp);
  const bool any_host = std::any_of(all.begin(), all.end(), [](const auto& c) { return c.type == "host"; });
  for (const SdpCandidate& c : all) {
    if (c.type == "host") host_seen = true;
    if (c.v6) {
      out.v6 = out.v6 || IsInternetIp6(c.address);
    } else if (c.type == "srflx") {
      if (!host_seen && any_host) {
        out.mapped = c.v4;
      } else if (std::find(out.seen.begin(), out.seen.end(), c.v4) == out.seen.end()) {
        out.seen.push_back(c.v4);
      }
    }
  }
  // A PC with its own address on the internet has no srflx. Only without one: some VPNs' cards have such addresses too.
  for (const SdpCandidate& c : all) {
    if (out.seen.empty() && c.type == "host" && !c.v6 && IsInternetIp(c.v4.ip)) out.seen.push_back(c.v4);
  }
  // This program puts one address of the friend's into all of them. Another one is a made-up code's: packets would go to
  // two strangers instead of, at worst, one.
  if (!out.seen.empty()) {
    const uint32_t ip = out.seen[0].ip;
    std::erase_if(out.seen, [ip](const Endpoint& e) { return e.ip != ip; });
    if (out.mapped && out.mapped->ip != ip) out.mapped.reset();
  }
  out.strict = out.seen.size() > 1;
  return out;
}

PortGuess::PortGuess(std::vector<uint16_t> seen, bool strict, uint32_t seed, uint16_t low, uint16_t high)
    : seen_(std::move(seen)), strict_(strict), state_(seed | 1), low_(low), high_(std::max(low, high)) {}

uint16_t PortGuess::Next() {
  const int turn = count_++;
  // 1, -1, 2, -2 ... beside each port that was seen, then again: the router forgets after half a minute.
  const int reach = strict_ ? 256 : 64;
  for (int tries = 0; !seen_.empty() && (!strict_ || turn % 5 == 0) && tries < 2 * reach; ++tries) {
    const int at = near_++;
    const int step = at / int(seen_.size()) % (2 * reach);
    const int beside = seen_[size_t(at) % seen_.size()] + (step % 2 ? -(step / 2 + 1) : step / 2 + 1);
    if (beside >= low_ && beside <= high_) return uint16_t(beside);
  }
  state_ ^= state_ << 13;
  state_ ^= state_ >> 17;
  state_ ^= state_ << 5;
  return uint16_t(low_ + state_ % (uint32_t(high_) - low_ + 1));
}

struct ConnectHelp::Impl {
  Options options;
  std::optional<OwnRoute> route;
  std::unique_ptr<NatProbe> probe;

  std::mutex mutex;
  std::condition_variable wake;
  uint16_t port = 0;                  // (mutex) the connection's own, known with its first address
  std::unique_ptr<RouterPort> router;  // (mutex)
  std::optional<Endpoint> seen;       // (mutex) what libjuice's STUN server saw
  bool code_out = false, told_old = false;  // (mutex)
  bool stop = false, connected = false, failed = false;  // (mutex)
  std::vector<coop_ice_pair_t> pairs;       // (mutex) the last look at them: a failed connection has none any more
  int heard = 0;                            // (mutex)
  NatSeen nat;                        // from Improve on
  MapResult said = MapResult::kSearching;
  bool v6 = false;
  std::optional<FriendNet> other;
  std::unique_ptr<SideDoors> doors;  // the thread's until it has ended
  std::thread thread;

  void Say(const std::string& line) const {
    if (options.say) options.say(line);
  }
  bool Internet(uint32_t ip) const { return options.test_loopback || IsInternetIp(ip); }

  RouterMapping Mapping() {
    std::lock_guard lock(mutex);
    if (router) return router->mapping();
    return {options.router && !port ? MapResult::kSearching : MapResult::kNoAnswer, MapWay::kNone, {}};
  }

  // The router's port can be reached from the internet: not when that router sits behind another one.
  bool Usable(const RouterMapping& m) {
    std::lock_guard lock(mutex);
    return m.result == MapResult::kOpen && (m.outside.ip == 0 || !seen || seen->ip == m.outside.ip);
  }

  // Step 3, until the connection stands or is given up.
  void Run() {
    Help();
    std::lock_guard lock(mutex);
    if (connected && doors) doors->Connected();
  }

  // What the connection tries, and how often the friend was heard. Not with the mutex held: libjuice's callbacks take it
  // while they hold a lock of libjuice's that coop_ice_pairs needs.
  void Look(uint16_t own) {
    coop_ice_pair_t now[96];
    int count_heard = 0;
    const int count = coop_ice_pairs(own, now, 96, &count_heard);
    std::lock_guard lock(mutex);
    if (count > 0) {
      pairs.assign(now, now + count);
      heard = count_heard;
    }
  }

  void Help() {
    std::unique_lock lock(mutex);
    if (wake.wait_for(lock, std::chrono::seconds(3), [this] { return stop || connected; })) return;
    const uint16_t own = port;
    lock.unlock();

    const bool mine_strict = nat.kind == NatKind::kStrict, mine_mapped = Usable(Mapping());
    // Behind a strict router of one's own a guess goes out of another port each time and opens nothing, unless the friend's
    // packets come in through the mapped port: then it opens this PC's firewall for them.
    std::vector<Endpoint> targets;
    for (const Endpoint& e : other->seen) {
      if (Internet(e.ip) && (targets.empty() || e.ip == targets[0].ip)) targets.push_back(e);
    }
    const bool guess = options.guess && !targets.empty() && (!mine_strict || mine_mapped);
    // Doors need a friend whose port is known and stays: a normal router's, or a mapped one.
    SideDoors::Options d;
    if (other->mapped) d.friends.push_back(*other->mapped);
    if (!other->strict && !other->seen.empty() && std::find(d.friends.begin(), d.friends.end(), other->seen[0]) == d.friends.end()) {
      d.friends.push_back(other->seen[0]);
    }
    std::erase_if(d.friends, [this](const Endpoint& e) { return !Internet(e.ip); });
    d.juice_port = own;
    d.bind_ip = ParseIp(options.bind).value_or(0);
    // Also when it isn't known: two of the three servers asked may be out of reach.
    const bool open_doors = options.guess && !d.friends.empty() && (mine_strict || nat.kind == NatKind::kUnknown);
    if (open_doors) doors = std::make_unique<SideDoors>(d);
    if (guess || open_doors) Say(std::string("NET help guesses=") + YesNo(guess) + " doors=" + YesNo(open_doors));

    std::vector<uint16_t> ports;
    for (const Endpoint& e : targets) ports.push_back(e.port);
    PortGuess next(ports, other->strict, std::random_device{}(), options.test_low, options.test_high);
    const auto packet = StunHeader(kStunIndication, NewStunId());
    // A friend who isn't known to be behind a strict router: an older add-on doesn't say so, but mostly it is a normal one
    // and the host is still pasting the reply code. A few guesses are enough there, the next ports in a row.
    Pace pace(other->strict ? kGuessesPerSecond : kQuietGuessesPerSecond, other->strict ? 10 : 2);
    auto look = Clock::now();
    lock.lock();
    while (!wake.wait_for(lock, Ms(20), [this] { return stop || connected; })) {
      lock.unlock();
      if (Clock::now() >= look) {
        Look(own);
        look = Clock::now() + std::chrono::seconds(1);
      }
      if (!guess) {
        lock.lock();
        continue;
      }
      for (int due = pace.Due(Clock::now()); due > 0; --due) {
        coop_ice_send(own, targets[0].ip, next.Next(), packet.data(), int(packet.size()));
      }
      lock.lock();
    }
  }
};

ConnectHelp::ConnectHelp(Options options) : impl_(std::make_unique<Impl>()) {
  impl_->options = std::move(options);
  const Options& o = impl_->options;
  StartSockets();
  if (o.test_router) {
    impl_->route = OwnRoute{o.test_router->local_ip, o.test_router->gateway, false};
  } else {
    impl_->route = RouteToInternet();
  }
  if (!o.stun.empty()) {
    std::vector<std::string> servers{o.stun};
    servers.insert(servers.end(), o.stun_more.begin(), o.stun_more.end());
    impl_->probe = std::make_unique<NatProbe>(std::move(servers), ParseIp(o.bind).value_or(0));
  }
}

ConnectHelp::~ConnectHelp() {
  {
    std::lock_guard lock(impl_->mutex);
    impl_->stop = true;
  }
  impl_->wake.notify_all();
  if (impl_->thread.joinable()) impl_->thread.join();
  impl_->doors.reset();
  std::unique_ptr<RouterPort> router;
  {
    std::lock_guard lock(impl_->mutex);
    router = std::move(impl_->router);
  }
  router.reset();  // closes the port, for at most half a second
  StopSockets();
}

void ConnectHelp::LocalCandidate(const std::string& candidate) {
  const auto found = ReadCandidate(candidate);
  if (!found) return;
  Impl& i = *impl_;
  bool old = false;
  {
    std::lock_guard lock(i.mutex);
    if (i.stop) return;
    if (found->type == "host" && i.port == 0) {
      i.port = found->v4.port;
      const Options& o = i.options;
      // Only a home router is asked: not a VPN's far end, and not when the connection is tied to one card anyway.
      const bool home = i.route && !i.route->vpn && IsHomeIp(i.route->gateway) && !IsInternetIp(i.route->local_ip) && o.bind.empty();
      if (o.router && (o.test_router || home)) {
        RouterPort::Options r = o.test_router.value_or(RouterPort::Options{});
        r.gateway = i.route->gateway;
        r.local_ip = i.route->local_ip;
        i.router = std::make_unique<RouterPort>(r, i.port);
      }
    }
    if (found->type == "srflx" && !found->v6) {
      // Another address than the one in the code: the line was reconnected, or the router forgot the port.
      old = i.seen && *i.seen != found->v4 && i.code_out && !i.connected && !std::exchange(i.told_old, true);
      i.seen = found->v4;
    }
  }
  if (old) i.Say("NET code=outdated");
}

bool ConnectHelp::WaitForCode(std::future<void>& gathered, const std::function<bool()>& cancelled) {
  Impl& i = *impl_;
  const auto start = Clock::now();  // the gathering began just before; this object may be older (a guest reads a code first)
  for (;;) {
    const bool all = gathered.wait_for(Ms(20)) == std::future_status::ready;
    if (cancelled && cancelled()) return false;
    const auto waited = std::chrono::duration_cast<Ms>(Clock::now() - start);
    // libjuice gathers for up to 23.5 s when one of its two STUN addresses doesn't answer (a home with broken IPv6): the
    // other one's answer is all a code needs.
    bool enough = all || waited >= kSlowGathering;
    {
      std::lock_guard lock(i.mutex);
      enough = enough || (i.seen && waited >= kCodeWait);
    }
    if (!enough) continue;
    const bool helpers = (!i.probe || i.probe->done()) && i.Mapping().result != MapResult::kSearching;
    if (helpers || waited >= kCodeWait) return true;
  }
}

std::string ConnectHelp::Improve(const std::string& sdp) {
  Impl& i = *impl_;
  if (i.probe) i.nat = i.probe->seen();
  RouterMapping map = i.Mapping();
  std::string out = sdp;
  const std::vector<SdpCandidate> own = SdpCandidates(sdp);
  std::optional<Endpoint> seen;
  uint16_t port = 0;
  std::string v6_type;
  for (const SdpCandidate& c : own) {
    if (c.type == "host" && port == 0) port = c.v4.port;
    if (c.type == "srflx" && !c.v6 && !seen) seen = c.v4;
    i.v6 = i.v6 || (c.v6 && IsInternetIp6(c.address));
  }
  // A PC with its own address on the internet has no srflx: libjuice leaves out what it has already.
  const bool answered = seen || i.nat.answers > 0;

  if (i.v6 && i.options.bind.empty()) {
    const std::string sends_from = OwnIp6();
    if (!sends_from.empty() && std::none_of(own.begin(), own.end(), [&](const SdpCandidate& c) { return c.address == sends_from; })) {
      out = WithCandidate(out, sends_from, port, "host", false);
    }
  }
  // Behind the others, so an older add-on tries it last: the port a strict router gave for another server. It is a sign for
  // the friend's add-on more than an address.
  if (i.nat.kind == NatKind::kStrict && seen) {
    const Endpoint& second = i.nat.first->port != seen->port ? *i.nat.first : *i.nat.second;
    out = WithCandidate(out, IpText(seen->ip), second.port, "srflx", false);
  }
  // In front of them: the router's port. Its address as the internet sees it, the router's own word only without STUN: behind
  // a second router it would be none of the internet's (kBehindOther then).
  if (map.result == MapResult::kOpen) {
    const Endpoint at{seen ? seen->ip : map.outside.ip, map.outside.port};
    if (seen && map.outside.ip != 0 && map.outside.ip != seen->ip) {
      map.result = MapResult::kBehindOther;
    } else if (at.ip != 0 && i.Internet(at.ip)) {
      out = WithCandidate(out, IpText(at.ip), at.port, "srflx", true);
    }
  }
  i.said = map.result;
  {
    std::lock_guard lock(i.mutex);
    i.code_out = true;
  }
  i.Say(std::string("NET nat=") + Word(i.nat.kind) + " stun=" + YesNo(answered) + " map=" + Word(map) + " ipv6=" + YesNo(i.v6) +
        " vpn=" + YesNo(i.route && i.route->vpn));
  return out;
}

void ConnectHelp::Begin(const std::string& friends) {
  Impl& i = *impl_;
  if (i.other) return;
  i.other = ReadFriend(friends);
  i.Say(std::string("NET friend nat=") + (i.other->strict ? "strict" : i.other->seen.empty() ? "unknown" : "normal") +
        " stun=" + YesNo(!i.other->seen.empty()) + " mapped=" + YesNo(i.other->mapped.has_value()) + " ipv6=" + YesNo(i.other->v6));
  i.thread = std::thread([&i] { i.Run(); });
}

void ConnectHelp::Connected() {
  Impl& i = *impl_;
  {
    std::lock_guard lock(i.mutex);
    i.connected = true;
  }
  i.wake.notify_all();  // its thread does the rest: this may be a callback of the connection's
}

void ConnectHelp::Failed() {
  Impl& i = *impl_;
  uint16_t port = 0;
  bool outdated = false;
  {
    std::lock_guard lock(i.mutex);
    if (i.connected || std::exchange(i.failed, true)) return;
    port = i.port;
    outdated = i.told_old;
  }
  const RouterMapping map = i.Mapping();
  i.Look(port);
  int by_type[5] = {}, v6 = 0, answered = 0, heard = 0;
  {
    std::lock_guard lock(i.mutex);
    heard = i.heard;
    for (const coop_ice_pair_t& pair : i.pairs) {
      ++by_type[std::clamp(pair.type, 0, 4)];
      v6 += pair.ipv6 != 0;
      answered += pair.answered != 0;
    }
  }
  // The one reason that helps most, for the launcher's next step.
  const bool mapped = i.Usable(map);
  const FriendNet other = i.other.value_or(FriendNet{});
  const bool stun = i.nat.answers > 0 || [&] {
    std::lock_guard lock(i.mutex);
    return i.seen.has_value();
  }();
  const char* why = "no_answer";
  if (outdated) {
    why = "code_outdated";
  } else if (!stun && !i.v6) {
    why = "own_blocked";
  } else if (i.other && other.seen.empty() && !other.mapped && !other.v6) {
    why = "friend_blocked";
  } else if (i.route && i.route->vpn) {
    why = "own_vpn";
  } else if (i.nat.kind == NatKind::kStrict && other.strict && !mapped && !other.mapped) {
    why = "both_strict";
  } else if (i.nat.kind == NatKind::kStrict) {
    why = "own_strict";
  } else if (other.strict) {
    why = "friend_strict";
  }
  if (i.said == MapResult::kSearching && map.result != i.said) i.Say(std::string("NET map=") + Word(map));
  i.Say("NET tried host=" + std::to_string(by_type[1]) + " srflx=" + std::to_string(by_type[2]) + " prflx=" + std::to_string(by_type[3]) +
        " v6=" + std::to_string(v6) + " answered=" + std::to_string(answered) + " heard=" + std::to_string(std::min(heard, 9999)) +
        " why=" + why);
}

}  // namespace coop::net
