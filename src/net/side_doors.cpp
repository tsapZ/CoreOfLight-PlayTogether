#include "net/side_doors.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

#include "net/ice_extra.h"
#include "net/pace.h"

namespace coop::net {
namespace {

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::milliseconds;

constexpr int kMostOpened = 6;  // more than one may get through; ICE picks one of them
constexpr int kRoundMs = 2500;  // every door asks again that often

struct Door {
  Socket out = kNoSocket;  // towards the friend
  Socket in = kNoSocket;   // towards libjuice, once the friend came through
  Endpoint from;           // where the friend's packets come from
  Clock::time_point used;  // libjuice last sent something this way
};

}  // namespace

struct SideDoors::Impl {
  Options options;
  std::vector<Door> doors;
  std::thread thread;
  std::atomic<bool> stop{false}, connected{false};
  std::atomic<int> opened{0};

  Endpoint Juice() const { return {options.bind_ip ? options.bind_ip : 0x7F000001, options.juice_port}; }

  void Ask(const Door& door) const {
    uint8_t check[600];
    const int size = coop_ice_check(options.juice_port, check, sizeof check);
    if (size <= 0) return;
    for (const Endpoint& to : options.friends) SendTo(door.out, to, check, size_t(size));
  }

  void FromFriend(Door& door) {
    uint8_t data[2048];
    Endpoint from;
    for (int n = 0; n < 64; ++n) {
      const int got = ReceiveFrom(door.out, data, sizeof data, &from);
      if (got < 0) return;
      if (std::find(options.friends.begin(), options.friends.end(), from) == options.friends.end()) continue;
      if (door.in == kNoSocket) {
        if (opened >= kMostOpened) continue;
        door.in = OpenUdp({Juice().ip, 0});
        if (door.in == kNoSocket) continue;
        const int room = 1 << 20;
        for (const Socket s : {door.in, door.out}) {
          setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&room), sizeof room);
          setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&room), sizeof room);
        }
        door.from = from;
        door.used = Clock::now();
        ++opened;
        Ask(door);  // the friend's router lets this one in now
      }
      if (from == door.from) SendTo(door.in, Juice(), data, size_t(got));
    }
  }

  void FromJuice(Door& door) {
    uint8_t data[2048];
    Endpoint from;
    for (int n = 0; n < 64; ++n) {
      const int got = ReceiveFrom(door.in, data, sizeof data, &from);
      if (got < 0) return;
      if (from != Juice()) continue;
      door.used = Clock::now();
      SendTo(door.out, door.from, data, size_t(got));
    }
  }

  void Run() {
    std::vector<PollEntry> entries;
    Pace pace(options.doors * 1000 / kRoundMs, 10);  // spread over the round, not all in one burst
    size_t asked = 0;  // doors asked at, over all rounds
    while (!stop) {
      if (!connected) {
        for (int due = pace.Due(Clock::now()); due > 0 && !stop && !connected; --due, ++asked) {
          const size_t i = asked % size_t(options.doors);
          if (i >= doors.size()) {
            const Socket s = OpenUdp({options.bind_ip, 0});
            if (s == kNoSocket) break;
            doors.push_back({s, kNoSocket, {}, {}});
          }
          // An open door goes on asking: the friend's guess may have come through before any of its checks could get into
          // the friend's router. Once enough are open the others are quiet, or they fill the friend's list of addresses.
          if (doors[i].in != kNoSocket || opened < kMostOpened) Ask(doors[i]);
        }
      } else {
        const auto now = Clock::now();
        std::erase_if(doors, [&](const Door& d) {
          if (d.in != kNoSocket && now - d.used < std::chrono::seconds(40)) return false;
          CloseSocket(d.out);
          if (d.in != kNoSocket) CloseSocket(d.in);
          return true;
        });
        if (doors.empty()) return;
      }
      entries.clear();
      for (const Door& d : doors) {
        entries.push_back({});
        entries.back().fd = d.out;
        entries.back().events = POLLIN;
      }
      for (const Door& d : doors) {
        if (d.in == kNoSocket) continue;
        entries.push_back({});
        entries.back().fd = d.in;
        entries.back().events = POLLIN;
      }
      if (entries.empty()) {
        std::this_thread::sleep_for(Ms(20));
        continue;
      }
      if (Poll(entries.data(), entries.size(), connected ? 100 : 10) <= 0) continue;
      const size_t ins = doors.size();
      size_t in = ins;
      for (size_t i = 0; i < ins; ++i) {
        const bool had_in = doors[i].in != kNoSocket;
        if (entries[i].revents) FromFriend(doors[i]);
        if (had_in && entries[in++].revents) FromJuice(doors[i]);
      }
    }
  }
};

SideDoors::SideDoors(const Options& options) : impl_(std::make_unique<Impl>()) {
  impl_->options = options;
  impl_->options.doors = std::clamp(options.doors, 10, 400);
  if (options.friends.size() > 2) impl_->options.friends.resize(2);
  if (!StartSockets()) return;
  impl_->thread = std::thread([impl = impl_.get()] { impl->Run(); });
}

SideDoors::~SideDoors() {
  impl_->stop = true;
  if (impl_->thread.joinable()) {
    impl_->thread.join();
    for (const Door& d : impl_->doors) {
      if (d.out != kNoSocket) CloseSocket(d.out);
      if (d.in != kNoSocket) CloseSocket(d.in);
    }
    StopSockets();
  }
}

void SideDoors::Connected() { impl_->connected = true; }
int SideDoors::opened() const { return impl_->opened; }

}  // namespace coop::net
