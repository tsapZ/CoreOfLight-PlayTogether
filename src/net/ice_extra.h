// What cmake/ice_extra.c adds to libjuice: the connection's own socket for the few packets that open a router for the
// friend's PC, and what its checks came to. `local_port` names the connection (its host candidates' UDP port); addresses are
// IPv4 in host byte order. For any thread but the connection's own callbacks.
#pragma once

#include <cstdint>

extern "C" {

struct coop_ice_pair_t {
  int type;  // the friend's candidate: 1 host, 2 srflx, 3 prflx, 4 relay
  int ipv6;
  int answered;
};

// Sends `data` out of the connection's own socket; negative when there is no such connection.
int coop_ice_send(uint16_t local_port, uint32_t ip, uint16_t port, const void* data, int size);

// A connectivity check as the connection itself would send it, signed with the friend's password, for another socket
// (net/side_doors.h); its length, negative before both codes are known.
int coop_ice_check(uint16_t local_port, void* buffer, int size);

// The address pairs tried so far, and how many valid checks of the friend's arrived. Negative: no such connection.
int coop_ice_pairs(uint16_t local_port, coop_ice_pair_t* pairs, int max, int* heard);

}  // extern "C"
