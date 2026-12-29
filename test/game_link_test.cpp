// The link between two own copies (src/net/game_link.h): two links joined in memory, as on two PCs (here two loopback nets), and a plain
// socket as each game. Exit code 0 when all pass.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <thread>

#include "net/game_link.h"
#include "net/sockets.h"

namespace {

using SOCKET = coop::net::Socket;
constexpr SOCKET kNone = coop::net::kNoSocket;
// The games' own ports. Linux keeps those below 1024 for root, so the test takes others there.
#ifdef _WIN32
constexpr uint16_t kPort = 1000, kSessionPort = 1201;
#else
constexpr uint16_t kPort = 11000, kSessionPort = 11201;
#endif
const std::string kFrom = ":" + std::to_string(kPort);

int g_failed = 0;
void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++g_failed;
}

sockaddr_in At(const char* ip, uint16_t port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  inet_pton(AF_INET, ip, &a.sin_addr);
  a.sin_port = htons(port);
  return a;
}

SOCKET Game(const char* ip, uint16_t port) {
  const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  const sockaddr_in a = At(ip, port);
  coop::net::ReceiveTimeout(s, 1500);
  return bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof(a)) == 0 ? s : kNone;
}

void SendTo(SOCKET s, const std::string& text, const char* ip, uint16_t port) {
  const sockaddr_in a = At(ip, port);
  sendto(s, text.data(), int(text.size()), 0, reinterpret_cast<const sockaddr*>(&a), sizeof(a));
}

// "text from ip:port", or "nothing".
std::string Heard(SOCKET s) {
  char buffer[2000], ip[32] = "";
  sockaddr_in from{};
  coop::net::SocketLength size = sizeof(from);
  const int got = int(recvfrom(s, buffer, sizeof(buffer), 0, reinterpret_cast<sockaddr*>(&from), &size));
  if (got < 0) return "nothing";
  inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
  return std::string(buffer, size_t(got)) + " from " + ip + ":" + std::to_string(ntohs(from.sin_port));
}

}  // namespace

int main() {
  namespace fs = std::filesystem;
  using coop::net::GameLink;
  using coop::net::ParseGameLink;
  coop::net::StartSockets();

  Check(!ParseGameLink("127.0.0.2"), "one address is not enough");
  Check(!ParseGameLink("127.0.0.2,127.0.0.2"), "two different addresses");
  Check(!ParseGameLink("127.0.0.2,192.168.1.5"), "never an address of the network");
  Check(!ParseGameLink("127.0.0.2,127.0.0.3,x,900"), "a loopback net is 0 to 255");
  const auto plain = ParseGameLink("127.0.0.2,127.0.0.3");
  Check(plain && plain->own == 0x7F000002 && plain->other == 0x7F000003 && plain->folder.empty(), "both addresses read");

  const auto said = [](const std::vector<std::byte>& m) { return coop::net::ParseOwnGame(m.data(), m.size()); };
  auto message = coop::net::OwnGameMessage("SuperChargers");
  Check(said(message) && said(message)->understood && said(message)->name == "SuperChargers", "the game's name gets over");
  message[1] = std::byte{9};
  Check(said(message) && !said(message)->understood, "another version is told apart");
  Check(!said(coop::net::OwnGameMessage("a\nENDED")) && !said(coop::net::OwnGameMessage("")) &&
            !said(coop::net::OwnGameMessage(std::string(33, 'a'))) && !said({std::byte{'M'}}),
        "no name with a line break, none without a letter, none too long");

  const fs::path root = fs::temp_directory_path() / ("game_link_test_" + std::to_string(std::random_device{}()));
  fs::create_directories(root / "a");
  fs::create_directories(root / "b");
  auto a = *ParseGameLink("127.0.0.2,127.0.0.3," + (root / "a").string() + ",57");
  auto b = *ParseGameLink("127.0.0.3,127.0.0.2," + (root / "b").string() + ",58");
  a.ports = b.ports = {kPort, kSessionPort};
  std::unique_ptr<GameLink> link_a, link_b;
  link_b = std::make_unique<GameLink>(
      b, [&](const auto& m) { link_a->OnPacket(m.data(), m.size()); return true; },
      [&](const auto& m) { link_a->OnParty(m.data(), m.size()); return true; });
  int party_tries = 0;
  link_a = std::make_unique<GameLink>(
      a, [&](const auto& m) { link_b->OnPacket(m.data(), m.size()); return true; },
      [&](const auto& m) {
        if (++party_tries < 3) return false;  // the connection isn't up yet
        link_b->OnParty(m.data(), m.size());
        return true;
      });
  Check(link_a->error().empty() && link_b->error().empty(), "both links are open");

  const SOCKET game_a = Game("127.0.57.2", kPort), game_b = Game("127.0.58.3", kPort),
               session_b = Game("127.0.58.3", kSessionPort);
  Check(game_a != kNone && game_b != kNone && session_b != kNone, "both games have their ports");
  SendTo(game_a, "hello", "127.0.57.3", kPort);
  Check(Heard(game_b) == "hello from 127.0.58.2" + kFrom, "a's packet reaches b, from the address b knows a at");
  SendTo(game_b, std::string(1264, 'x'), "127.0.58.2", kPort);
  Check(Heard(game_a) == std::string(1264, 'x') + " from 127.0.57.3" + kFrom, "the longest packet a console sends goes back");
  SendTo(game_a, "", "127.0.57.3", kPort);
  Check(Heard(game_b) == " from 127.0.58.2" + kFrom, "an empty packet is one too");
  SendTo(game_a, "session", "127.0.57.3", kSessionPort);
  Check(Heard(session_b) == "session from 127.0.58.2" + kFrom, "the second port is its own lane");

  const SOCKET stranger = Game("127.0.59.9", kPort);
  SendTo(stranger, "boo", "127.0.57.3", kPort);
  Check(Heard(game_b) == "nothing", "another program's packet stays here");
  const std::byte bad[] = {std::byte{0}, std::byte{80}, std::byte{3}, std::byte{232}, std::byte{1}};
  link_b->OnPacket(bad, sizeof(bad));
  link_b->OnPacket(bad, 3);
  Check(Heard(game_b) == "nothing", "a message for other ports or too short is dropped");

  const std::string party(332, 'P');
  std::ofstream(root / "a" / "party_7F000002.bin", std::ios::binary) << party;
  std::string there;
  for (int i = 0; i < 80 && there.empty(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::ifstream in(root / "b" / "party_7F000002.bin", std::ios::binary);
    there.assign(std::istreambuf_iterator<char>(in), {});
  }
  Check(there == party && party_tries == 3, "a's description is in b's folder, at the third try");
  fs::remove(root / "b" / "party_7F000002.bin");
  link_b->OnParty(bad, sizeof(bad));
  Check(!fs::exists(root / "b" / "party_7F000002.bin"), "a description of another size is dropped");

  auto taken = GameLink(a, [](const auto&) { return true; }, [](const auto&) { return true; }).error();
  Check(taken.find("taken") != std::string::npos, "a second link on the same address says so");
#ifndef _WIN32
  int lowest = 1024;  // the first port a user's program may take
  std::ifstream("/proc/sys/net/ipv4/ip_unprivileged_port_start") >> lowest;
  if (geteuid() != 0 && lowest > 1000) {
    a.ports = {1000, 1201};
    const auto refused = GameLink(a, [](const auto&) { return true; }, [](const auto&) { return true; }).error();
    Check(refused == "port 1000 is not for programs of a user here", "the games' own port says why it can't be had");
  }
#endif
  for (const SOCKET s : {game_a, game_b, session_b, stranger}) coop::net::CloseSocket(s);
  link_a.reset();
  link_b.reset();
  std::error_code ec;
  fs::remove_all(root, ec);
  coop::net::StopSockets();
  std::printf("%d failed\n", g_failed);
  return g_failed ? 1 : 0;
}
