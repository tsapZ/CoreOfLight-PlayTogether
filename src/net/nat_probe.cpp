#include "net/nat_probe.h"

#include <chrono>
#include <mutex>
#include <thread>

#ifndef _WIN32
#include <netdb.h>
#endif

namespace coop::net {
namespace {

using Clock = std::chrono::steady_clock;

std::optional<Endpoint> Resolve(const std::string& server) {
  const size_t colon = server.rfind(':');
  if (colon == std::string::npos) return std::nullopt;
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  addrinfo* list = nullptr;
  if (getaddrinfo(server.substr(0, colon).c_str(), server.substr(colon + 1).c_str(), &hints, &list) != 0) return std::nullopt;
  std::optional<Endpoint> found;
  for (const addrinfo* a = list; a && !found; a = a->ai_next) {
    if (a->ai_family == AF_INET) found = FromSockaddr(*reinterpret_cast<const sockaddr_in*>(a->ai_addr));
  }
  freeaddrinfo(list);
  return found;
}

}  // namespace

NatSeen JudgeNat(const std::vector<std::optional<Endpoint>>& seen, const Endpoint& own) {
  NatSeen out;
  for (const auto& one : seen) {
    if (!one) continue;
    ++out.answers;
    if (!out.first) {
      out.first = one;
    } else if (!out.second && *one != *out.first) {
      out.second = one;
    }
  }
  if (out.first && *out.first == own) {
    out.kind = NatKind::kNone;
  } else if (out.second) {
    out.kind = NatKind::kStrict;
  } else if (out.answers >= 2) {
    out.kind = NatKind::kNormal;
  }
  return out;
}

struct NatProbe::State {
  std::mutex mutex;
  NatSeen seen;
  std::atomic<bool> stop{false}, done{false};
};

NatProbe::NatProbe(std::vector<std::string> servers, uint32_t bind_ip) : state_(std::make_shared<State>()) {
  // Detached, and with a share of the state only: getaddrinfo can take many seconds when the name server is gone.
  std::thread([state = state_, servers = std::move(servers), bind_ip] {
    if (!StartSockets()) {
      state->done = true;
      return;
    }
    std::vector<std::optional<Endpoint>> targets, answers(servers.size());
    for (const std::string& server : servers) targets.push_back(Resolve(server));
    const Socket s = OpenUdp({bind_ip, 0});
    if (s != kNoSocket) {
      Endpoint own = OwnEndpoint(s);
      // The address the socket sends from: a second one, "connected", which sends nothing.
      if (const Socket route = own.ip == 0 ? OpenUdp() : kNoSocket; route != kNoSocket) {
        for (const auto& target : targets) {
          if (!target) continue;
          const sockaddr_in there = ToSockaddr(*target);
          if (connect(route, reinterpret_cast<const sockaddr*>(&there), sizeof there) == 0) own.ip = OwnEndpoint(route).ip;
          break;
        }
        CloseSocket(route);
      }
      std::vector<StunId> ids;
      for (size_t i = 0; i < servers.size(); ++i) ids.push_back(NewStunId());
      const auto start = Clock::now();
      const int send_at[] = {0, 250, 700, 1300};
      size_t sent = 0;
      for (;;) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
        size_t open = 0, answered = 0;
        for (size_t i = 0; i < targets.size(); ++i) {
          open += targets[i] && !answers[i];
          answered += answers[i].has_value();
        }
        // Two servers' word is enough; the third gets a moment, it may be one that sees more (another address).
        if (state->stop || ms >= 2000 || open == 0 || (answered >= 2 && ms >= 400)) break;
        if (sent < std::size(send_at) && ms >= send_at[sent]) {
          ++sent;
          for (size_t i = 0; i < targets.size(); ++i) {
            if (!targets[i] || answers[i]) continue;
            const auto request = StunHeader(kStunRequest, ids[i]);
            SendTo(s, *targets[i], request.data(), request.size());
          }
        }
        PollEntry entry{};
        entry.fd = s;
        entry.events = POLLIN;
        Poll(&entry, 1, 20);
        uint8_t data[1500];
        Endpoint from;
        for (int got; (got = ReceiveFrom(s, data, sizeof data, &from)) >= 0;) {
          for (size_t i = 0; i < targets.size(); ++i) {
            if (!targets[i] || answers[i] || from != *targets[i]) continue;
            answers[i] = ParseStunAnswer(data, size_t(got), ids[i]);
          }
          std::lock_guard lock(state->mutex);
          state->seen = JudgeNat(answers, own);
        }
      }
      CloseSocket(s);
    }
    state->done = true;
    StopSockets();
  }).detach();
}

NatProbe::~NatProbe() { state_->stop = true; }

bool NatProbe::done() const { return state_->done; }

NatSeen NatProbe::seen() const {
  std::lock_guard lock(state_->mutex);
  return state_->seen;
}

}  // namespace coop::net
