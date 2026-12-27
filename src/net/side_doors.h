// For a player behind a strict router (net/nat_probe.h), whose friend's router is a normal one. The friend can't know which
// port the strict router gives a packet to them. So this side opens many: a few hundred sockets, each sending the friend a
// connectivity check, so the router holds a few hundred ports open towards the friend. The friend's side sends single packets
// to ports by guess (net/connect_help.cpp), and one of them soon meets an open one: with 200 doors among 64000 ports and
// 60 guesses a second, half of all tries within 5 s and 98 of 100 within 30 s (test/connect_test.cpp counts it). The same
// way as Tailscale's ("How NAT traversal works", the birthday paradox).
//
// The door that got an answer then carries the connection: it passes packets on to libjuice's socket over 127.0.0.1, which
// takes the door for one more address of the friend's. ICE's own checks decide whether it is used, so a stranger's packet
// gets nobody in.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "net/endpoint.h"

namespace coop::net {

class SideDoors {
 public:
  struct Options {
    std::vector<Endpoint> friends;  // where the friend's router takes packets, two at most
    uint16_t juice_port = 0;        // the connection (net/ice_extra.h)
    uint32_t bind_ip = 0;           // the network card it is tied to, 0 for any
    int doors = 200;
  };
  explicit SideDoors(const Options& options);
  ~SideDoors();
  SideDoors(const SideDoors&) = delete;
  SideDoors& operator=(const SideDoors&) = delete;

  // The connection stands: the doors nobody came through close.
  void Connected();
  int opened() const;  // doors that got a packet of the friend's

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace coop::net
