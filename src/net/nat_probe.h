// Which kind of router (NAT) this PC sits behind. A router gives an outgoing connection a port of its own on the public
// address. A normal one keeps that port whoever the packets go to, so the port a STUN server saw is the one a friend can
// send to. A strict one ("symmetric") takes another port for every target: what the server saw is then no use to the friend.
// Told apart with one socket that asks two servers: the same port in both answers, or two.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "net/endpoint.h"

namespace coop::net {

enum class NatKind { kUnknown, kNone, kNormal, kStrict };

struct NatSeen {
  NatKind kind = NatKind::kUnknown;
  int answers = 0;               // servers that answered
  std::optional<Endpoint> first, second;  // what two of them saw; `second` only from a strict one
};

// `seen`: each server's answer, in the servers' order; `own`: the socket's address on this PC.
NatSeen JudgeNat(const std::vector<std::optional<Endpoint>>& seen, const Endpoint& own);

class NatProbe {
 public:
  // servers: "host:port", asked together from one socket at `bind_ip` (0: any card). Never waits: a thread asks for up to
  // two seconds, and a name server that hangs holds nobody up.
  explicit NatProbe(std::vector<std::string> servers, uint32_t bind_ip = 0);
  ~NatProbe();
  NatProbe(const NatProbe&) = delete;
  NatProbe& operator=(const NatProbe&) = delete;

  bool done() const;
  NatSeen seen() const;  // what is known so far

 private:
  struct State;
  std::shared_ptr<State> state_;
};

}  // namespace coop::net
