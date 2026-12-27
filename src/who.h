// Who sits at the other end: a name and a figure's picture (its id and variant, the launcher draws its own picture of
// it), for the seats on the launcher's co-op screen. Only sent when the player wants it (the launcher's switch, --me=);
// no figure data, no file names. docs/security.md.
//
// On the control channel, once each way, first byte kWho:  [kWho][id, 2 bytes][variant, 2 bytes][name, 0-32 bytes UTF-8]
// The other side's text never goes to the launcher as it came (a line break in a name could fake a status line): PEER
// carries it as hex, and only text that passes CleanName gets that far.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace coop {

constexpr uint8_t kWho = 'N';
constexpr size_t kWhoNameMax = 32;  // bytes

constexpr uint16_t kNoPicture = 0xFFFF;  // not 0: figure 0 is Whirlwind

struct Who {
  uint16_t id = kNoPicture, variant = kNoPicture;
  std::string name;              // "": none
};

// `text` when it is a name to show: UTF-8 without control characters, line or paragraph separators and the marks that
// turn the writing direction round (they could reorder the launcher's own text), at most kWhoNameMax bytes; "" otherwise.
inline std::string CleanName(std::string_view text) {
  if (text.size() > kWhoNameMax) return {};
  for (size_t i = 0; i < text.size();) {
    const uint8_t c = uint8_t(text[i]);
    const int more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
    if (more < 0 || i + size_t(more) >= text.size()) return {};
    uint32_t code = more == 0 ? c : c & (0x3Fu >> more);
    for (int k = 1; k <= more; ++k) {
      const uint8_t next = uint8_t(text[i + size_t(k)]);
      if ((next & 0xC0) != 0x80) return {};
      code = code << 6 | (next & 0x3F);
    }
    constexpr uint32_t kLeast[] = {0, 0x80, 0x800, 0x10000};
    if (code < kLeast[more] || code > 0x10FFFF || (code >= 0xD800 && code < 0xE000)) return {};  // overlong, surrogates
    if (code < 0x20 || (code >= 0x7F && code < 0xA0)) return {};
    if (code == 0x061C || (code >= 0x200B && code <= 0x200F) || (code >= 0x2028 && code <= 0x202E) ||
        (code >= 0x2060 && code <= 0x206F) || code == 0xFEFF) {
      return {};
    }
    i += size_t(more) + 1;
  }
  return std::string(text);
}

inline std::string ToHex(std::string_view bytes) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out;
  for (const char c : bytes) {
    out.push_back(kDigits[uint8_t(c) >> 4]);
    out.push_back(kDigits[uint8_t(c) & 15]);
  }
  return out;
}

inline std::optional<std::string> FromHex(std::string_view hex) {
  if (hex.size() % 2 != 0) return std::nullopt;
  const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
  std::string out;
  for (size_t i = 0; i < hex.size(); i += 2) {
    const int high = digit(hex[i]), low = digit(hex[i + 1]);
    if (high < 0 || low < 0) return std::nullopt;
    out.push_back(char(high << 4 | low));
  }
  return out;
}

// "<id>,<variant>,<name in hex>" (--me=); nullopt when it isn't that.
inline std::optional<Who> ParseWhoOption(std::string_view text) {
  Who who;
  for (uint16_t* number : {&who.id, &who.variant}) {
    uint32_t value = 0;
    size_t i = 0;
    for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
      value = value * 10 + uint32_t(text[i] - '0');
      if (value > 0xFFFF) return std::nullopt;
    }
    if (i == 0 || i >= text.size() || text[i] != ',') return std::nullopt;
    *number = uint16_t(value);
    text.remove_prefix(i + 1);
  }
  const auto name = FromHex(text);
  if (!name) return std::nullopt;
  who.name = CleanName(*name);
  return who;
}

inline std::vector<std::byte> WhoMessage(const Who& who) {
  std::vector<std::byte> data = {std::byte{kWho}, std::byte(who.id & 0xFF), std::byte(who.id >> 8),
                                 std::byte(who.variant & 0xFF), std::byte(who.variant >> 8)};
  for (const char c : who.name) data.push_back(std::byte(c));
  return data;
}

inline std::optional<Who> ParseWhoMessage(const std::vector<std::byte>& data) {
  if (data.size() < 5 || data.size() > 5 + kWhoNameMax || data[0] != std::byte{kWho}) return std::nullopt;
  Who who;
  who.id = uint16_t(uint16_t(data[1]) | uint16_t(data[2]) << 8);
  who.variant = uint16_t(uint16_t(data[3]) | uint16_t(data[4]) << 8);
  who.name = CleanName({reinterpret_cast<const char*>(data.data()) + 5, data.size() - 5});
  return who;
}

// The line for the launcher: "PEER <id> <variant> <name in hex>".
inline std::string WhoLine(const Who& who) {
  return "PEER " + std::to_string(who.id) + " " + std::to_string(who.variant) + " " + ToHex(who.name);
}

}  // namespace coop
