// Asks the home router to let one UDP port through to this PC while a session is made or runs: PCP (RFC 6887), NAT-PMP
// (RFC 6886) and UPnP (Internet Gateway Device), whichever the router speaks first. A friend behind a strict router can then
// send to that port although nobody knows the friend's own port beforehand.
//
// What keeps it small: only this one port, only over UDP, only for ten minutes at a time (renewed while the session lasts), so
// a killed program leaves nothing open for long; a router that opens ports only for good, or for longer than asked, gets none
// (UPnP's rule is read back: some take the ten minutes and keep it for good). Only the router
// that this PC's packets go through is asked, and only its own answers count. Every port asked for is closed at the end,
// answered or not; a rule that was there before is neither replaced nor closed. They are untrusted: every reader below
// checks lengths and takes numbers and addresses only (test/router_port_test.cpp).
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "net/endpoint.h"

namespace coop::net {

enum class MapWay { kNone, kPcp, kNatPmp, kUpnp };
enum class MapResult {
  kSearching,
  kNoAnswer,     // no router that speaks any of the three, or it is switched off there
  kRefused,      // the router said no
  kBehindOther,  // it opened a port, but it has no address on the internet itself: another router in front
  kOpen,
};

struct RouterMapping {
  MapResult result = MapResult::kSearching;
  MapWay way = MapWay::kNone;
  Endpoint outside;  // kOpen: the port on the router, its address 0 when the router didn't say
};

// --- The answers' readers -------------------------------------------------------------------------

struct PcpAnswer {
  uint8_t result = 0;  // 0: open
  uint32_t lifetime_s = 0;
  Endpoint outside;
};
using PcpNonce = std::array<uint8_t, 12>;
std::vector<uint8_t> PcpRequest(const PcpNonce& nonce, uint32_t local_ip, uint16_t port, uint16_t outside, uint32_t lifetime_s);
std::optional<PcpAnswer> ParsePcp(const uint8_t* data, size_t size, const PcpNonce& nonce, uint16_t port);

struct PmpAnswer {
  uint16_t result = 0;  // 0: fine
  bool is_address = false;  // the answer to PmpAddressRequest, else to PmpMapRequest
  uint32_t ip = 0;
  uint16_t outside = 0;
  uint32_t lifetime_s = 0;
};
std::vector<uint8_t> PmpAddressRequest();
std::vector<uint8_t> PmpMapRequest(uint16_t port, uint16_t outside, uint32_t lifetime_s);
std::optional<PmpAnswer> ParsePmp(const uint8_t* data, size_t size, uint16_t port);

struct HttpPlace {
  uint32_t ip = 0;
  uint16_t port = 80;
  std::string path;
};
// "http://<IPv4>[:port]/path" with nothing in it that could end a line of a request.
std::optional<HttpPlace> ParseHttpUrl(std::string_view url);
// The device description's address in a router's answer to the search.
std::optional<HttpPlace> ParseSsdpAnswer(std::string_view answer);

struct UpnpService {
  std::string type;  // one of the three kinds this program knows
  HttpPlace control;
};
// The services in a router's description that open ports, at most four, all on the router itself (`from`).
std::vector<UpnpService> ParseUpnpDescription(std::string_view xml, const HttpPlace& from);

struct HttpAnswer {
  int status = 0;
  std::string body;
};
// `whole`: the connection is closed, no more comes. nullopt: not complete yet, or no HTTP.
std::optional<HttpAnswer> ParseHttpAnswer(std::string_view data, bool whole);
// The text between <tag> and </tag>, a prefix ("s:tag") and attributes allowed; empty without it.
std::string XmlText(std::string_view xml, std::string_view tag);

// --- The opening itself -----------------------------------------------------------------------------

class RouterPort {
 public:
  struct Options {
    uint32_t gateway = 0;   // the router (net/own_route.h)
    uint32_t local_ip = 0;  // this PC's address towards it
    uint32_t lifetime_s = 600;
    uint32_t least_lifetime_s = 60;  // a router that grants less isn't asked more often for it
    // Tests (a stand-in router on 127.x.x.x): its ports, and no search over the whole network.
    uint16_t pcp_port = 5351, ssdp_port = 1900;
    bool multicast = true;
    bool any_ip_is_internet = false;
  };
  // Starts asking for `port`, on a thread of its own: gives up after eight seconds.
  RouterPort(const Options& options, uint16_t port);
  // Closes the port again (the router is told, for at most 0.7 s).
  ~RouterPort();
  RouterPort(const RouterPort&) = delete;
  RouterPort& operator=(const RouterPort&) = delete;

  RouterMapping mapping() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace coop::net
