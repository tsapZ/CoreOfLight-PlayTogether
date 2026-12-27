// Two homes with a router each and the internet between them, on this PC's loopback (127.x.x.x) and nowhere else. A player's
// program is tied to its home's address; whatever it sends to an address of the internet lands in this program, which owns
// all of them: it does what the sender's router would do (another port, the public address), then what the other router and
// the firewall behind it would (let it in or not), and passes it on from the sender's public address.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "fake_router.h"
#include "net/endpoint.h"

namespace fake {

enum class Ports {
  kSame,    // one port, whoever the packets go to: a normal router
  kRandom,  // another one for every target, anywhere: a strict one
  kInOrder  // another one for every target, the next free one
};
enum class LetsIn {
  kAnyone,   // once the port exists
  kAddress,  // only an address this home has sent to
  kExact     // only an address and port this home has sent to: nearly every home router
};

struct Home {
  uint32_t inside = 0, outside = 0;  // set by the world
  Ports ports = Ports::kSame;
  LetsIn lets_in = LetsIn::kExact;
  bool firewall = false;        // the PC's own: takes only what comes from where it has sent to
  bool udp_blocked = false;     // nothing gets out
  int forgets_s = 0;            // a port unused that long is gone (0: never)
  uint16_t low = 20000;         // the ports it hands out, all of them the world's sockets
  int count = 40;
  int apart = 1;                // from one of them to the next
  std::optional<RouterSetup> router;  // opens ports when asked
};

class World {
 public:
  using Clock = std::chrono::steady_clock;

  // `number` keeps worlds that run at the same time apart (1 to 200).
  World(int number, Home a, Home b) {
    const uint32_t net = 0x7F000000 | uint32_t(number) << 16;
    homes_[0].home = a;
    homes_[1].home = b;
    for (int i = 0; i < 2; ++i) {
      Side& s = homes_[i];
      s.home.inside = net | uint32_t(i + 1) << 8 | 1;
      s.home.outside = net | uint32_t(i + 11) << 8 | 1;
      for (int k = 0; k < s.home.count; ++k) {
        const Endpoint at{s.home.outside, uint16_t(s.home.low + k * s.home.apart)};
        const Socket socket = coop::net::OpenUdp(at);
        if (socket == coop::net::kNoSocket) continue;  // taken or reserved by Windows: one port less
        s.free.push_back(at.port);
        s.sockets[at.port] = socket;
        listen_.push_back({socket, i, at});
      }
      if (s.free.size() < 20) std::printf("     only %zu ports for a home (%d)\n", s.free.size(), coop::net::SocketError());
      if (s.home.ports == Ports::kRandom) std::shuffle(s.free.begin(), s.free.end(), random_);
      if (s.home.router) {
        RouterSetup r = *s.home.router;
        r.ip = net | uint32_t(i + 1) << 8 | 254;
        if (r.outside == 0) r.outside = s.home.outside;
        s.router = std::make_unique<Router>(r);
        s.router->on_open = [this, i](uint16_t outside, const Endpoint& inside) {
          std::lock_guard lock(mutex_);
          homes_[i].open[outside] = inside;
          added_.push_back({coop::net::kNoSocket, i, {homes_[i].home.outside, outside}});
        };
        s.router->on_close = [this, i](uint16_t outside) {
          std::lock_guard lock(mutex_);
          homes_[i].open.erase(outside);
        };
        s.router->Start();
      }
    }
    for (int i = 0; i < 2; ++i) {
      const Endpoint at{net | uint32_t(i + 31) << 8 | 1, 23478};
      servers_[i] = at;
      listen_.push_back({coop::net::OpenUdp(at), 2 + i, at});
    }
    thread_ = std::thread([this] { Run(); });
  }
  ~World() {
    stop_ = true;
    thread_.join();
    for (Side& s : homes_) s.router.reset();
    for (const Listen& l : listen_) coop::net::CloseSocket(l.socket);
  }

  std::string server(int i) const { return coop::net::IpText(servers_[i].ip) + ":" + std::to_string(servers_[i].port); }
  uint32_t inside(int i) const { return homes_[i].home.inside; }
  const Router* router(int i) const { return homes_[i].router.get(); }
  const Home& home(int i) const { return homes_[i].home; }
  // The first STUN server falls silent.
  void SilenceServer(bool silent) { silent_ = silent; }
  int dropped() const { return dropped_; }

 private:
  struct Port {
    uint16_t port = 0;
    Endpoint inside;
    Clock::time_point used;
  };
  struct Side {
    Home home;
    std::map<uint16_t, Socket> sockets;
    std::vector<uint16_t> free;
    size_t next = 0;
    std::map<std::pair<Endpoint, Endpoint>, Port> handed;    // (inside, target or none) -> its port
    std::map<std::pair<uint16_t, Endpoint>, Clock::time_point> sent;  // the port has sent there
    std::set<std::pair<uint16_t, uint32_t>> sent_ip;
    std::set<std::pair<Endpoint, Endpoint>> pc_sent;         // the PC's firewall: (inside, target)
    std::map<uint16_t, Endpoint> open;                       // asked for (mutex_)
    std::map<std::pair<Endpoint, Endpoint>, uint16_t> came_in;  // through such a port: answers leave by it too
    std::unique_ptr<Router> router;
  };
  struct Listen {
    Socket socket;
    int who;  // 0, 1: a home; 2, 3: a STUN server
    Endpoint at;
  };

  bool Forgotten(const Side& s, Clock::time_point used) const {
    return s.home.forgets_s > 0 && Clock::now() - used > std::chrono::seconds(s.home.forgets_s);
  }

  // The port a packet from `inside` to `to` leaves by; 0 for none.
  uint16_t Out(Side& s, const Endpoint& inside, const Endpoint& to) {
    if (s.home.udp_blocked) return 0;
    s.pc_sent.insert({inside, to});
    if (const auto it = s.came_in.find({inside, to}); it != s.came_in.end()) return it->second;
    Port& p = s.handed[{inside, s.home.ports == Ports::kSame ? Endpoint{} : to}];
    if (p.port == 0 || Forgotten(s, p.used)) {
      if (s.next >= s.free.size()) return 0;
      p = {s.free[s.next++], inside, {}};
    }
    p.used = Clock::now();
    s.sent[{p.port, to}] = p.used;
    s.sent_ip.insert({p.port, to.ip});
    return p.port;
  }

  // Who in the home gets a packet for its public port.
  std::optional<Endpoint> In(Side& s, uint16_t port, const Endpoint& from) {
    std::optional<Endpoint> inside;
    {
      std::lock_guard lock(mutex_);
      if (const auto it = s.open.find(port); it != s.open.end()) inside = it->second;
    }
    if (inside) {
      s.came_in[{*inside, from}] = port;
    } else {
      for (const auto& [key, p] : s.handed) {
        if (p.port == port && !Forgotten(s, p.used)) inside = p.inside;
      }
      if (!inside) return std::nullopt;
      if (s.home.lets_in == LetsIn::kAddress && !s.sent_ip.count({port, from.ip})) return std::nullopt;
      if (s.home.lets_in == LetsIn::kExact) {
        const auto it = s.sent.find({port, from});
        if (it == s.sent.end() || Forgotten(s, it->second)) return std::nullopt;
      }
    }
    if (s.home.firewall && !s.pc_sent.count({*inside, from})) return std::nullopt;
    return inside;
  }

  void Packet(const Listen& at, const Endpoint& from, const uint8_t* data, size_t size) {
    int who = -1;
    for (int i = 0; i < 2; ++i) {
      if (from.ip == homes_[i].home.inside) who = i;
    }
    if (who < 0 || at.who == who) return;  // nobody's, or a home that talks to its own public address
    const uint16_t port = Out(homes_[who], from, at.at);
    if (port == 0) return;
    const Endpoint seen{homes_[who].home.outside, port};
    if (at.who >= 2) {
      if (size < 20 || data[0] != 0 || data[1] != 1 || (silent_ && at.who == 2)) return;
      coop::net::StunId id;
      std::copy(data + 8, data + 20, id.begin());
      auto head = coop::net::StunHeader(coop::net::kStunAnswer, id);
      head[3] = 12;
      std::vector<uint8_t> answer(head.begin(), head.end());
      const uint32_t ip = seen.ip ^ 0x2112A442;
      const uint16_t masked = seen.port ^ 0x2112;
      for (const int b : {0, 0x20, 0, 8, 0, 1, masked >> 8, masked & 0xFF, int(ip >> 24), int(ip >> 16 & 0xFF), int(ip >> 8 & 0xFF),
                          int(ip & 0xFF)}) {
        answer.push_back(uint8_t(b));
      }
      coop::net::SendTo(at.socket, from, answer.data(), answer.size());
      return;
    }
    const auto inside = In(homes_[at.who], at.at.port, seen);
    if (!inside) {
      ++dropped_;
      return;
    }
    coop::net::SendTo(homes_[who].sockets[port], *inside, data, size);
  }

  void Run() {
    std::vector<PollEntry> entries(listen_.size());
    for (size_t i = 0; i < listen_.size(); ++i) {
      entries[i].fd = listen_[i].socket;
      entries[i].events = POLLIN;
    }
    std::vector<uint8_t> data(65536);
    while (!stop_) {
      {
        // A port opened by asking is one more socket, unless it is one of those the router hands out.
        std::lock_guard lock(mutex_);
        for (Listen& l : added_) {
          if (homes_[l.who].sockets.count(l.at.port)) continue;
          l.socket = coop::net::OpenUdp(l.at);
          if (l.socket == coop::net::kNoSocket) continue;
          homes_[l.who].sockets[l.at.port] = l.socket;
          listen_.push_back(l);
          entries.push_back({});
          entries.back().fd = l.socket;
          entries.back().events = POLLIN;
        }
        added_.clear();
      }
      if (coop::net::Poll(entries.data(), entries.size(), 20) <= 0) continue;
      for (size_t i = 0; i < listen_.size(); ++i) {
        if (!entries[i].revents) continue;
        Endpoint from;
        for (int got, n = 0; n < 64 && (got = coop::net::ReceiveFrom(listen_[i].socket, data.data(), data.size(), &from)) >= 0; ++n) {
          Packet(listen_[i], from, data.data(), size_t(got));
        }
      }
    }
  }

  Side homes_[2];
  Endpoint servers_[2];
  std::vector<Listen> listen_;
  std::mt19937 random_{std::random_device{}()};
  std::mutex mutex_;
  std::vector<Listen> added_;  // (mutex_)
  std::thread thread_;
  std::atomic<bool> stop_{false}, silent_{false};
  std::atomic<int> dropped_{0};
};

}  // namespace fake
