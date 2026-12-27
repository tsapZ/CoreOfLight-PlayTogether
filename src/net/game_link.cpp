#include "net/game_link.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace coop::net {
namespace {

constexpr size_t kPartySize = 332;   // SuperChargers' description of a session
constexpr size_t kMostPacket = 1500;
constexpr DWORD kReportUnreachable = _WSAIOW(IOC_VENDOR, 12);  // SIO_UDP_CONNRESET

// A message is the game's packet behind four bytes: the port it came from and the port it goes to, high byte first.
constexpr size_t kHead = 4;

sockaddr_in Address(uint32_t ip, uint16_t port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(ip);
  a.sin_port = htons(port);
  return a;
}

uint32_t Real(uint32_t ip, int net) { return (ip & 0xFFFF00FF) | uint32_t(net) << 8; }

std::filesystem::path PartyFile(const std::filesystem::path& folder, uint32_t ip) {
  char name[32];
  std::snprintf(name, sizeof(name), "party_%08X.bin", ip);
  return folder / name;
}

}  // namespace

std::optional<GameLinkSettings> ParseGameLink(const std::string& text) {
  std::vector<std::string> parts(1);
  for (const char c : text) {
    if (c == ',') {
      parts.emplace_back();
    } else {
      parts.back() += c;
    }
  }
  if (parts.size() < 2) return std::nullopt;
  while (parts.size() > 4) {  // commas in the folder's name: the loopback net is the last part
    parts[2] += "," + parts[3];
    parts.erase(parts.begin() + 3);
  }
  GameLinkSettings s;
  for (int i = 0; i < 2; ++i) {
    in_addr a{};
    if (inet_pton(AF_INET, parts[i].c_str(), &a) != 1) return std::nullopt;
    const uint32_t ip = ntohl(a.s_addr);
    if (ip >> 24 != 127) return std::nullopt;  // the link is never open to the network
    (i == 0 ? s.own : s.other) = ip;
  }
  if (s.own == s.other) return std::nullopt;
  if (parts.size() > 2) s.folder = std::filesystem::path(std::u8string(parts[2].begin(), parts[2].end()));
  if (parts.size() > 3) {
    if (parts[3].empty() || parts[3].size() > 3 || !std::all_of(parts[3].begin(), parts[3].end(), [](char c) { return c >= '0' && c <= '9'; })) {
      return std::nullopt;
    }
    s.loopback_net = std::stoi(parts[3]);
    if (s.loopback_net > 255) return std::nullopt;
  }
  return s;
}

bool IsGameName(const std::string& name) {
  return !name.empty() && name.size() <= 32 && std::all_of(name.begin(), name.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
  });
}

std::vector<std::byte> OwnGameMessage(const std::string& name) {
  std::vector<std::byte> message{std::byte{kOwnGame}, std::byte{kOwnGameVersion}};
  for (const char c : name) message.push_back(std::byte(c));
  return message;
}

std::optional<OwnGame> ParseOwnGame(const std::byte* data, size_t size) {
  if (size < 2 || data[0] != std::byte{kOwnGame}) return std::nullopt;
  if (data[1] != std::byte{kOwnGameVersion}) return OwnGame{};
  OwnGame game{true, std::string(reinterpret_cast<const char*>(data + 2), size - 2)};
  if (!IsGameName(game.name)) return std::nullopt;
  return game;
}

GameLink::GameLink(GameLinkSettings settings, Send packet, Send party, Count count)
    : settings_(std::move(settings)), send_packet_(std::move(packet)), send_party_(std::move(party)), count_(std::move(count)) {
  WSADATA data;
  if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
    error_ = "no network";
    return;
  }
  started_ = true;
  for (const uint16_t port : settings_.ports) {
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
      error_ = "no socket";
      return;
    }
    sockets_.push_back(s);
    BOOL report = FALSE;  // a packet to a game that isn't there yet is no error
    DWORD returned = 0;
    WSAIoctl(s, kReportUnreachable, &report, sizeof(report), nullptr, 0, &returned, nullptr, nullptr);
    u_long nonblocking = 1;
    ioctlsocket(s, FIONBIO, &nonblocking);
    const sockaddr_in at = Address(Real(settings_.other, settings_.loopback_net), port);
    if (bind(s, reinterpret_cast<const sockaddr*>(&at), sizeof(at)) != 0) {
      error_ = "port " + std::to_string(port) + " is taken (" + std::to_string(WSAGetLastError()) + ")";
      return;
    }
  }
  thread_ = std::thread([this] { Run(); });
}

void GameLink::Stop() {
  stop_ = true;
  if (thread_.joinable()) thread_.join();
}

GameLink::~GameLink() {
  Stop();
  for (const uintptr_t s : sockets_) closesocket(SOCKET(s));
  if (started_) WSACleanup();
}

void GameLink::LookForParty() {
  if (settings_.folder.empty()) return;
  std::ifstream in(PartyFile(settings_.folder, settings_.own), std::ios::binary);
  std::vector<std::byte> now(kPartySize);
  if (!in.read(reinterpret_cast<char*>(now.data()), std::streamsize(now.size()))) return;
  if (now != party_) {
    party_ = std::move(now);
    party_sent_ = false;
  }
  if (!party_sent_) party_sent_ = send_party_(party_);
}

void GameLink::Run() {
  using Clock = std::chrono::steady_clock;
  Clock::time_point look{}, counted = Clock::now();
  uint64_t out_then = 0, in_then = 0;
  std::vector<std::byte> message(kHead + kMostPacket);
  while (!stop_) {
    if (const auto now = Clock::now(); now >= look) {
      look = now + std::chrono::milliseconds(500);
      LookForParty();
      if (count_ && now - counted >= std::chrono::seconds(10)) {
        counted = now;
        const uint64_t out = out_, in = in_;
        if (out != out_then || in != in_then) count_(out - out_then, in - in_then);
        out_then = out, in_then = in;
      }
    }
    std::vector<WSAPOLLFD> wait;
    for (const uintptr_t s : sockets_) wait.push_back({SOCKET(s), POLLRDNORM, 0});
    if (WSAPoll(wait.data(), ULONG(wait.size()), 100) <= 0) continue;
    for (size_t i = 0; i < wait.size(); ++i) {
      if (!(wait[i].revents & POLLRDNORM)) continue;
      for (;;) {
        sockaddr_in from{};
        int from_size = sizeof(from);
        const int got = recvfrom(wait[i].fd, reinterpret_cast<char*>(message.data() + kHead), int(kMostPacket), 0,
                                 reinterpret_cast<sockaddr*>(&from), &from_size);
        if (got < 0) break;
        // Only the own game's: another program on this PC could send here too.
        if (ntohl(from.sin_addr.s_addr) != Real(settings_.own, settings_.loopback_net)) continue;
        const uint16_t port_from = ntohs(from.sin_port), port_to = settings_.ports[i];
        message[0] = std::byte(port_from >> 8), message[1] = std::byte(port_from & 0xFF);
        message[2] = std::byte(port_to >> 8), message[3] = std::byte(port_to & 0xFF);
        if (send_packet_({message.begin(), message.begin() + kHead + got})) ++out_;
      }
    }
  }
}

void GameLink::OnPacket(const std::byte* data, size_t size) {
  if (!error_.empty() || size < kHead || size > kHead + kMostPacket) return;
  const uint16_t port_from = uint16_t(uint16_t(data[0]) << 8 | uint16_t(data[1]));
  const uint16_t port_to = uint16_t(uint16_t(data[2]) << 8 | uint16_t(data[3]));
  const auto from = std::find(settings_.ports.begin(), settings_.ports.end(), port_from);
  if (from == settings_.ports.end() || std::find(settings_.ports.begin(), settings_.ports.end(), port_to) == settings_.ports.end()) return;
  const sockaddr_in to = Address(Real(settings_.own, settings_.loopback_net), port_to);
  ++in_;
  sendto(SOCKET(sockets_[size_t(from - settings_.ports.begin())]), reinterpret_cast<const char*>(data + kHead), int(size - kHead), 0,
         reinterpret_cast<const sockaddr*>(&to), sizeof(to));
}

void GameLink::OnParty(const std::byte* data, size_t size) {
  if (settings_.folder.empty() || size != kPartySize) return;
  const std::filesystem::path file = PartyFile(settings_.folder, settings_.other);
  std::filesystem::path part = file;
  part += ".part";
  {
    std::ofstream out(part, std::ios::binary);
    if (!out.write(reinterpret_cast<const char*>(data), std::streamsize(size))) return;
  }
  std::error_code ec;
  std::filesystem::rename(part, file, ec);
}

}  // namespace coop::net
