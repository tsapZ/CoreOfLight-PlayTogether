// fake_router <127.x.x.254> [upnp|pcp|pmp]: the stand-in router (fake_router.h) as a program, for tests of the add-on itself
// (cancel_test.py, --test-router=). Says "OPEN <n>" and "CLOSE <n>", n the ports open then; ends with its input.
#include <cstdio>
#include <cstring>

#include "fake_router.h"

int main(int argc, char** argv) {
  const uint32_t ip = argc > 1 ? coop::net::ParseIp(argv[1]).value_or(0) : 0;
  if (ip >> 24 != 127) return 64;  // on this PC only
  coop::net::StartSockets();
  fake::RouterSetup setup;
  setup.ip = ip;
  setup.outside = 0xCB007107;  // 203.0.113.7: no address of the internet, so it never gets into a code
  const char* const way = argc > 2 ? argv[2] : "upnp";
  setup.upnp = !std::strcmp(way, "upnp");
  setup.pcp = !std::strcmp(way, "pcp");
  setup.pmp = !std::strcmp(way, "pmp");
  fake::Router router(setup);
  const auto say = [&](const char* what) {
    std::printf("%s %d\n", what, int(router.open_ports().size()));
    std::fflush(stdout);
  };
  router.on_open = [&](uint16_t, const coop::net::Endpoint&) { say("OPEN"); };
  router.on_close = [&](uint16_t) { say("CLOSE"); };
  if (!router.ok) return 1;
  router.Start();
  say("READY");
  while (std::getchar() != EOF) {
  }
  return 0;
}
