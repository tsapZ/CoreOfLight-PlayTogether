// Two own copies of a game in their own online mode (SuperChargers, 2026-12-17), the add-on as the cable between them: each PC's game has a
// 127.x address of its own and believes the other player's game at a second one on the same PC. This link opens that second address, sends
// what the game sends there over the connection, and the other PC's link delivers it to its game as if it came from there. No change to the
// packets, no firewall question on either PC (loopback only), and NAT and encryption are the connection's.
//
// The game also needs the host's session description (who, key, address) before it can join. Each game writes its own one into a folder
// (party_<address>.bin), the link hands it over and writes the other side's.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace coop::net {

struct GameLinkSettings {
  uint32_t own = 0;    // this PC's game, host byte order (7F000002 = 127.0.0.2)
  uint32_t other = 0;  // where it believes the other player's game
  std::vector<uint16_t> ports{1000, 1201};
  std::filesystem::path folder;  // for the descriptions; empty: none
  // Only for both games on one PC (a test), where 127.0.0.2 can't be the game and the link at once: the third number of the addresses the
  // sockets really have (0 as above). The game must be told the same (--system_link_loopback_net).
  int loopback_net = 0;
};

// "<own>,<other>[,<folder>[,<loopback net>]]", addresses as 127.0.0.2; nothing if it isn't that or not a 127.x address.
// UTF-8. A folder may have commas in its name when the loopback net follows it (0: none).
std::optional<GameLinkSettings> ParseGameLink(const std::string& text);

// The host's word that this session is no stream: both play their own copy of this game (letters and digits, 1 to 32).
//   [kOwnGame][kOwnGameVersion][name]. Another version: the two add-ons carry the game's packets in different ways.
// The guest sends the same back once its side of the line is open: only then the host starts its game.
constexpr uint8_t kOwnGame = 'M';
constexpr uint8_t kOwnGameVersion = 1;
bool IsGameName(const std::string& name);
std::vector<std::byte> OwnGameMessage(const std::string& name);
struct OwnGame {
  bool understood = false;  // false: another version
  std::string name;
};
std::optional<OwnGame> ParseOwnGame(const std::byte* data, size_t size);  // nothing: no such message, or a broken one

class GameLink {
 public:
  // False: not sent, the connection isn't up. A packet is then lost (the game sends again), the description is tried again.
  using Send = std::function<bool(const std::vector<std::byte>&)>;
  // `packet` may lose and reorder, `party` may not. Both are called from this object's own thread.
  // `count`: every 10 s in which packets went either way, how many (out, in); from the same thread.
  using Count = std::function<void(uint64_t, uint64_t)>;
  GameLink(GameLinkSettings settings, Send packet, Send party, Count count = {});
  ~GameLink();
  // Ends the thread: after this neither function is called any more.
  void Stop();
  GameLink(const GameLink&) = delete;
  GameLink& operator=(const GameLink&) = delete;

  const std::string& error() const { return error_; }  // empty: open

  // From the connection: the other side's. Quick (one sendto on loopback), so a channel's callback may call them. Anything that isn't a
  // packet for one of the ports, or a description of the right size, is dropped.
  void OnPacket(const std::byte* data, size_t size);
  void OnParty(const std::byte* data, size_t size);

  uint64_t packets_out() const { return out_; }
  uint64_t packets_in() const { return in_; }

 private:
  void Run();
  void LookForParty();

  GameLinkSettings settings_;
  Send send_packet_, send_party_;
  Count count_;
  std::string error_;
  std::vector<uintptr_t> sockets_;  // one per port, bound to the other player's address
  std::vector<std::byte> party_;
  bool party_sent_ = false;  // the thread's own
  std::atomic<bool> stop_{false};
  std::atomic<uint64_t> out_{0}, in_{0};
  bool started_ = false;
  std::thread thread_;
};

}  // namespace coop::net
