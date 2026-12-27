#include "net/router_port.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <random>
#include <thread>

namespace coop::net {
namespace {

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::milliseconds;

constexpr uint8_t kUdp = 17;
constexpr size_t kMostHttp = 256 * 1024;
constexpr Ms kMostClosing{700};  // Core of Light gives a cancelled add-on 800 ms

void Put16(std::vector<uint8_t>& out, unsigned v) {
  out.push_back(uint8_t(v >> 8));
  out.push_back(uint8_t(v));
}
void Put32(std::vector<uint8_t>& out, uint32_t v) {
  Put16(out, v >> 16);
  Put16(out, v & 0xFFFF);
}
void PutMapped(std::vector<uint8_t>& out, uint32_t ip) {  // ::ffff:a.b.c.d
  out.insert(out.end(), 10, 0);
  Put16(out, 0xFFFF);
  Put32(out, ip);
}
uint16_t Get16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t Get32(const uint8_t* p) { return uint32_t(Get16(p)) << 16 | Get16(p + 2); }

char Lower(char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; }
bool SameText(std::string_view a, std::string_view b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}
std::string_view Trim(std::string_view s) {
  while (!s.empty() && std::isspace(uint8_t(s.front()))) s.remove_prefix(1);
  while (!s.empty() && std::isspace(uint8_t(s.back()))) s.remove_suffix(1);
  return s;
}
template <typename T>
std::optional<T> Number(std::string_view s, int base = 10) {
  T value{};
  const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), value, base);
  if (error != std::errc() || end != s.data() + s.size() || s.empty()) return std::nullopt;
  return value;
}

// The value of a header line, from a text of lines ("Name: value"); empty without it.
std::string_view Header(std::string_view head, std::string_view name) {
  while (!head.empty()) {
    const size_t end = head.find('\n');
    const std::string_view line = Trim(head.substr(0, end));
    head = end == std::string_view::npos ? std::string_view{} : head.substr(end + 1);
    const size_t colon = line.find(':');
    if (colon != std::string_view::npos && SameText(Trim(line.substr(0, colon)), name)) return Trim(line.substr(colon + 1));
  }
  return {};
}

// The element <tag> at or after `at`: where its text begins and ends, and where it is over.
struct Element {
  size_t begin = 0, end = 0, after = 0;
};
std::optional<Element> FindElement(std::string_view xml, std::string_view tag, size_t at) {
  while ((at = xml.find('<', at)) != std::string_view::npos) {
    ++at;
    const size_t close = xml.find('>', at);
    if (close == std::string_view::npos) return std::nullopt;
    std::string_view name = xml.substr(at, close - at);
    if (!name.empty() && name.back() == '/') {  // <tag/>
      at = close;
      continue;
    }
    name = name.substr(0, name.find_first_of(" \t\r\n"));
    const std::string whole(name);  // with its prefix: the same one closes it
    if (const size_t colon = name.find(':'); colon != std::string_view::npos) name.remove_prefix(colon + 1);
    if (name != tag) {
      at = close;
      continue;
    }
    size_t end = close;
    do {  // not "</serviceType" for "</service"
      end = xml.find("</" + whole, end + 1);
      if (end == std::string_view::npos || end + 2 + whole.size() >= xml.size()) return std::nullopt;
    } while (xml[end + 2 + whole.size()] != '>' && !std::isspace(uint8_t(xml[end + 2 + whole.size()])));
    const size_t after = xml.find('>', end);
    if (after == std::string_view::npos) return std::nullopt;
    return Element{close + 1, end, after + 1};
  }
  return std::nullopt;
}

}  // namespace

// --- PCP and NAT-PMP --------------------------------------------------------------------------------

std::vector<uint8_t> PcpRequest(const PcpNonce& nonce, uint32_t local_ip, uint16_t port, uint16_t outside, uint32_t lifetime_s) {
  std::vector<uint8_t> out{2, 1, 0, 0};  // version 2, MAP
  Put32(out, lifetime_s);
  PutMapped(out, local_ip);
  out.insert(out.end(), nonce.begin(), nonce.end());
  out.insert(out.end(), {kUdp, 0, 0, 0});
  Put16(out, port);
  Put16(out, outside);
  PutMapped(out, 0);  // any address of the router's
  return out;
}

std::optional<PcpAnswer> ParsePcp(const uint8_t* data, size_t size, const PcpNonce& nonce, uint16_t port) {
  if (size < 24 || size > 1100 || data[0] != 2 || data[1] != 0x81) return std::nullopt;
  PcpAnswer out;
  out.result = data[3];
  out.lifetime_s = Get32(data + 4);
  if (size < 60) return out.result != 0 ? std::optional(out) : std::nullopt;  // an error may come without the rest
  const uint8_t* map = data + 24;
  if (!std::equal(nonce.begin(), nonce.end(), map) || map[12] != kUdp || Get16(map + 16) != port) return std::nullopt;
  out.outside.port = Get16(map + 18);
  static constexpr uint8_t kMapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
  if (std::equal(std::begin(kMapped), std::end(kMapped), map + 20)) out.outside.ip = Get32(map + 32);
  if (out.result == 0 && (out.outside.port == 0 || out.lifetime_s == 0)) return std::nullopt;
  return out;
}

std::vector<uint8_t> PmpAddressRequest() { return {0, 0}; }

std::vector<uint8_t> PmpMapRequest(uint16_t port, uint16_t outside, uint32_t lifetime_s) {
  std::vector<uint8_t> out{0, 1, 0, 0};  // version 0, a UDP port
  Put16(out, port);
  Put16(out, outside);
  Put32(out, lifetime_s);
  return out;
}

std::optional<PmpAnswer> ParsePmp(const uint8_t* data, size_t size, uint16_t port) {
  if (size < 4 || data[0] != 0) return std::nullopt;
  PmpAnswer out;
  out.result = Get16(data + 2);
  if (data[1] == 128) {
    out.is_address = true;
    if (out.result != 0) return out;
    if (size < 12) return std::nullopt;
    out.ip = Get32(data + 8);
    return out;
  }
  if (data[1] != 129) return std::nullopt;
  if (out.result != 0) return out;
  if (size < 16 || Get16(data + 8) != port) return std::nullopt;
  out.outside = Get16(data + 10);
  out.lifetime_s = Get32(data + 12);
  if (out.outside == 0 || out.lifetime_s == 0) return std::nullopt;
  return out;
}

// --- UPnP's texts ---------------------------------------------------------------------------------------

std::optional<HttpPlace> ParseHttpUrl(std::string_view url) {
  if (url.size() > 512 || url.size() < 8 || !SameText(url.substr(0, 7), "http://")) return std::nullopt;
  for (const char c : url) {
    if (uint8_t(c) <= ' ' || uint8_t(c) >= 0x7F) return std::nullopt;
  }
  url.remove_prefix(7);
  const size_t slash = url.find('/');
  std::string_view host = url.substr(0, slash);
  HttpPlace out;
  out.path = slash == std::string_view::npos ? "/" : std::string(url.substr(slash));
  if (const size_t colon = host.find(':'); colon != std::string_view::npos) {
    const auto port = Number<uint16_t>(host.substr(colon + 1));
    if (!port || *port == 0) return std::nullopt;
    out.port = *port;
    host = host.substr(0, colon);
  }
  const auto ip = ParseIp(std::string(host));
  if (!ip) return std::nullopt;
  out.ip = *ip;
  return out;
}

std::optional<HttpPlace> ParseSsdpAnswer(std::string_view answer) {
  if (answer.size() > 4096 || !answer.starts_with("HTTP/1.") || answer.size() < 12 || answer.substr(9, 3) != "200") {
    return std::nullopt;
  }
  return ParseHttpUrl(Header(answer, "LOCATION"));
}

std::string XmlText(std::string_view xml, std::string_view tag) {
  const auto found = FindElement(xml, tag, 0);
  return found ? std::string(Trim(xml.substr(found->begin, found->end - found->begin))) : std::string();
}

std::vector<UpnpService> ParseUpnpDescription(std::string_view xml, const HttpPlace& from) {
  static constexpr std::string_view kTypes[] = {"urn:schemas-upnp-org:service:WANIPConnection:1",
                                                "urn:schemas-upnp-org:service:WANIPConnection:2",
                                                "urn:schemas-upnp-org:service:WANPPPConnection:1"};
  std::vector<UpnpService> out;
  if (xml.size() > kMostHttp) return out;
  HttpPlace base = from;
  if (const auto given = ParseHttpUrl(XmlText(xml, "URLBase")); given && given->ip == from.ip) base = *given;
  for (size_t at = 0; out.size() < 4;) {
    const auto service = FindElement(xml, "service", at);
    if (!service) break;
    at = service->after;
    const std::string_view inner = xml.substr(service->begin, service->end - service->begin);
    const std::string type = XmlText(inner, "serviceType");
    if (std::find(std::begin(kTypes), std::end(kTypes), type) == std::end(kTypes)) continue;
    std::string control = XmlText(inner, "controlURL");
    if (control.empty()) continue;
    if (!SameText(std::string_view(control).substr(0, 7), "http://")) {  // a path on the router
      control = "http://" + IpText(base.ip) + ":" + std::to_string(base.port) + (control[0] == '/' ? "" : "/") + control;
    }
    // Only the router itself: its description must not send this program to another device.
    const auto place = ParseHttpUrl(control);
    if (place && place->ip == from.ip) out.push_back({type, *place});
  }
  return out;
}

std::optional<HttpAnswer> ParseHttpAnswer(std::string_view data, bool whole) {
  if (data.size() < 12) return std::nullopt;
  if (!data.starts_with("HTTP/1.")) return std::nullopt;
  size_t end = data.find("\r\n\r\n"), skip = 4;
  if (end == std::string_view::npos) return std::nullopt;
  const auto status = Number<int>(data.substr(9, 3));
  if (!status) return std::nullopt;
  HttpAnswer out;
  out.status = *status;
  const std::string_view head = data.substr(0, end);
  std::string_view body = data.substr(end + skip);
  if (SameText(Header(head, "Transfer-Encoding"), "chunked")) {
    for (;;) {
      const size_t line = body.find("\r\n");
      if (line == std::string_view::npos) return std::nullopt;
      const std::string_view digits = Trim(body.substr(0, std::min(line, body.find(';'))));
      const auto size = Number<uint32_t>(digits, 16);
      if (!size || *size > kMostHttp) return std::nullopt;
      body.remove_prefix(line + 2);
      if (*size == 0) return out;
      if (body.size() < size_t(*size) + 2) return std::nullopt;
      out.body.append(body.substr(0, *size));
      if (out.body.size() > kMostHttp) return std::nullopt;
      body.remove_prefix(size_t(*size) + 2);
    }
  }
  if (const std::string_view length = Header(head, "Content-Length"); !length.empty()) {
    const auto size = Number<uint32_t>(length);
    if (!size || *size > kMostHttp || body.size() < *size) return std::nullopt;
    out.body = std::string(body.substr(0, *size));
    return out;
  }
  if (!whole) return std::nullopt;
  out.body = std::string(body);
  return out;
}

// --- Asking ------------------------------------------------------------------------------------------------

struct RouterPort::Impl {
  Options options;
  uint16_t port = 0;
  std::thread thread;
  Clock::time_point close_by;  // set before `stop`: all is closed by then, or left to its ten minutes
  std::atomic<bool> stop{false};
  std::condition_variable wake;
  mutable std::mutex mutex;
  RouterMapping now;  // (mutex)

  // A port UPnP was asked for. The answer can get lost (a cancel, a slow router) with the port open all the same, so each
  // stays here from before the question until the end.
  struct Asked {
    UpnpService service;
    uint16_t outside = 0;
    Clock::time_point ours_until{};  // it is certainly ours until then; later only the router can tell
  };

  // The thread's own:
  PcpNonce nonce{};
  bool pcp_asked = false, pmp_asked = false, pcp_port_spoke = false;
  std::vector<Asked> asked;
  uint16_t outside = 0;  // of the opened one
  uint32_t lifetime_s = 0;
  bool refused = false;
  std::optional<Endpoint> already;  // UPnP found the port open to this PC, not by its own doing
  Clock::time_point already_since{};
  bool too_long = false;  // PCP or NAT-PMP opened it for longer than asked, and it was told to close it

  void Set(const RouterMapping& m) {
    std::lock_guard lock(mutex);
    now = m;
  }
  // Its answer when the router opened the port: usable only with an address of the internet, or none said.
  void Open(MapWay way, const Endpoint& at, uint32_t seconds) {
    outside = at.port;
    lifetime_s = std::max(options.least_lifetime_s, std::min(seconds, options.lifetime_s));
    const bool usable = at.ip == 0 || options.any_ip_is_internet || IsInternetIp(at.ip);
    Set({usable ? MapResult::kOpen : MapResult::kBehindOther, way, at});
  }

  // What a request does when the program ends meanwhile: nothing depends on it, its answer is waited for a little (it may
  // have opened a port), or it is itself part of closing.
  enum class Ending { kDrop, kFinish, kClosing };

  // One request to the router's web server, answered within `limit`; nullopt when it isn't.
  std::optional<HttpAnswer> Http(const HttpPlace& place, const std::string& request, Ms limit, Ending ending) {
    const auto until = Clock::now() + limit;
    const auto time_left = [&] {
      const auto t = Clock::now();
      if (t >= until) return false;
      if (!stop) return true;
      return ending == Ending::kClosing ? t < close_by : ending == Ending::kFinish && t < close_by - Ms(400);
    };
    const Socket s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kNoSocket) return std::nullopt;
    struct Close {
      Socket s;
      ~Close() { CloseSocket(s); }
    } close{s};
    DontBlock(s);
    // From the address the port is asked for: routers open one only for the PC that asks.
    const sockaddr_in own = ToSockaddr({options.local_ip, 0});
    if (bind(s, reinterpret_cast<const sockaddr*>(&own), sizeof own) != 0) return std::nullopt;
    const sockaddr_in to = ToSockaddr({place.ip, place.port});
    connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof to);  // says "in progress"; the wait below tells
    std::string got;
    size_t sent = 0;
    while (time_left()) {
      PollEntry entry{};
      entry.fd = s;
      entry.events = sent < request.size() ? POLLOUT : POLLIN;
      if (Poll(&entry, 1, 20) <= 0) continue;
      if (sent < request.size()) {
        if (entry.revents & (POLLERR | POLLHUP | POLLNVAL)) return std::nullopt;
#ifdef _WIN32
        const int flags = 0;
#else
        const int flags = MSG_NOSIGNAL;
#endif
        const int n = int(send(s, request.data() + sent, int(request.size() - sent), flags));
        if (n <= 0) return std::nullopt;
        sent += size_t(n);
        continue;
      }
      char buffer[4096];
      const int n = int(recv(s, buffer, sizeof buffer, 0));
      if (n > 0) got.append(buffer, size_t(n));
      if (got.size() > kMostHttp + 8192) return std::nullopt;
      if (auto answer = ParseHttpAnswer(got, n <= 0)) return answer;
      if (n <= 0) return std::nullopt;
    }
    return std::nullopt;
  }

  std::optional<HttpAnswer> Soap(const UpnpService& to, std::string_view action, const std::string& arguments, Ms limit,
                                 Ending ending) {
    const std::string body = "<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" +
                             std::string(action) + " xmlns:u=\"" + to.type + "\">" + arguments + "</u:" + std::string(action) +
                             "></s:Body></s:Envelope>\r\n";
    return Http(to.control,
                "POST " + to.control.path + " HTTP/1.1\r\nHost: " + IpText(to.control.ip) + ":" +
                    std::to_string(to.control.port) + "\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"" + to.type +
                    "#" + std::string(action) + "\"\r\nContent-Length: " + std::to_string(body.size()) +
                    "\r\nConnection: close\r\n\r\n" + body,
                limit, ending);
  }

  static std::string UpnpPort(uint16_t external) {
    return "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(external) +
           "</NewExternalPort><NewProtocol>UDP</NewProtocol>";
  }

  // What the router's entry says besides.
  struct Entry {
    std::optional<uint32_t> lease_s;  // for how long still (0: for good), nullopt when it doesn't say
    bool other_pc = false;            // for an address that can be read and isn't this PC's
  };
  // Whose rule the router has for a port.
  enum class Rule { kNone, kOurs, kSomebodys, kSilent };
  Rule UpnpRule(const UpnpService& to, uint16_t external, Ms limit, Ending ending, Entry* entry = nullptr) {
    const auto answer = Soap(to, "GetSpecificPortMappingEntry", UpnpPort(external), limit, ending);
    if (!answer) return Rule::kSilent;
    if (answer->status == 200) {
      const uint32_t client = ParseIp(XmlText(answer->body, "NewInternalClient")).value_or(0);
      const bool ours = client == options.local_ip &&
                        Number<uint16_t>(XmlText(answer->body, "NewInternalPort")).value_or(0) == port;
      if (entry) *entry = {Number<uint32_t>(XmlText(answer->body, "NewLeaseDuration")), client != 0 && client != options.local_ip};
      return ours ? Rule::kOurs : Rule::kSomebodys;
    }
    // 606: there is one, not for us to see. Else 714, "no such entry", or some router's own number for it.
    return Number<int>(XmlText(answer->body, "errorCode")).value_or(0) == 606 ? Rule::kSomebodys : Rule::kNone;
  }

  // Whether the rule just made ends by itself: some routers take the ten minutes, say yes and keep it for good. One that
  // doesn't say so counts as one of them, or a killed program could leave the port open.
  bool TimeLimited(const UpnpService& to, uint16_t external, Entry* entry) {
    Rule rule = Rule::kSilent;
    for (int tries = 0; tries < 2 && !stop && rule == Rule::kSilent; ++tries) {
      rule = UpnpRule(to, external, Ms(1500), Ending::kDrop, entry);
    }
    return rule == Rule::kOurs && entry->lease_s && *entry->lease_s > 0 && *entry->lease_s <= options.lifetime_s;
  }

  // 0: open; else UPnP's error number, -1 for no answer.
  int UpnpAdd(const UpnpService& to, uint16_t external) {
    auto one = std::find_if(asked.begin(), asked.end(), [&](const Asked& a) {
      return a.outside == external && a.service.control.port == to.control.port && a.service.control.path == to.control.path;
    });
    const bool first = one == asked.end();
    if (first) one = asked.insert(asked.end(), Asked{to, external, {}});
    const auto before = Clock::now();
    const auto answer = Soap(to, "AddPortMapping",
                             "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(external) +
                                 "</NewExternalPort><NewProtocol>UDP</NewProtocol><NewInternalPort>" + std::to_string(port) +
                                 "</NewInternalPort><NewInternalClient>" + IpText(options.local_ip) +
                                 "</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>Core of Light co-op"
                                 "</NewPortMappingDescription><NewLeaseDuration>" +
                                 std::to_string(options.lifetime_s) + "</NewLeaseDuration>",
                             Ms(3000), Ending::kFinish);
    if (!answer) return -1;
    if (answer->status == 200) {
      one->ours_until = before + std::chrono::seconds(options.lifetime_s);
      Entry entry;
      if (!first || TimeLimited(to, external, &entry)) return 0;
      if (stop) return -1;  // Close does it
      // It said yes, and another PC has the port. Only an address says that: some routers show a device's name there, or
      // leave the port out, and the rule is the one just made.
      if (entry.other_pc) {
        asked.erase(one);
        return 718;
      }
      const auto closed = Soap(to, "DeletePortMapping", UpnpPort(external), Ms(2000), Ending::kFinish);
      // Erased only when that worked: Close tries again otherwise. (`one` still holds: nothing was added meanwhile.)
      if (closed && closed->status == 200) asked.erase(one);
      return 725;  // "only for good"
    }
    const int error = Number<int>(XmlText(answer->body, "errorCode")).value_or(501);
    if (first) {
      asked.erase(one);  // a clear no: nothing was opened
    } else if (error == 718) {
      one->ours_until = {};  // a renewal, and somebody else has it: the router is asked before it is closed
    }
    return error;
  }

  bool Upnp(const HttpPlace& description) {
    const auto page = Http(description,
                           "GET " + description.path + " HTTP/1.1\r\nHost: " + IpText(description.ip) + ":" +
                               std::to_string(description.port) + "\r\nConnection: close\r\n\r\n",
                           Ms(2500), Ending::kDrop);
    if (!page || page->status != 200) return false;
    for (const UpnpService& one : ParseUpnpDescription(page->body, description)) {
      uint16_t external = port;
      for (int attempt = 0; attempt < 3 && !stop; ++attempt) {
        // Looked at first: a rule somebody saved for this PC and this port would be replaced without a word.
        const Rule rule = UpnpRule(one, external, Ms(2000), Ending::kDrop);
        if (rule == Rule::kSilent) break;
        if (rule == Rule::kOurs && !too_long) {
          // Open to this PC already: PCP or NAT-PMP did it a moment ago and the answer is still on its way (Search waits for
          // it), or it is a rule from before. A second port would be one too many, and this one isn't UPnP's to close.
          already = Endpoint{0, external};
          if (const auto told = Soap(one, "GetExternalIPAddress", "", Ms(1500), Ending::kDrop); told && told->status == 200) {
            already->ip = ParseIp(XmlText(told->body, "NewExternalIPAddress")).value_or(0);
          }
          already_since = Clock::now();
          return false;
        }
        const int error = rule == Rule::kNone ? UpnpAdd(one, external) : 718;
        if (error == 0) {
          Endpoint at{0, external};
          if (const auto told = Soap(one, "GetExternalIPAddress", "", Ms(1500), Ending::kDrop); told && told->status == 200) {
            at.ip = ParseIp(XmlText(told->body, "NewExternalIPAddress")).value_or(0);
          }
          Open(MapWay::kUpnp, at, options.lifetime_s);
          return true;
        }
        // 718: somebody else's port. Any other no stays one: also 725, a router that only opens ports for good.
        if (error != 718) {
          refused = refused || error > 0;
          break;
        }
        std::random_device random;
        external = uint16_t(20000 + random() % 40000);
      }
    }
    return false;
  }

  // Granted for longer than asked: closed again, nothing may stay open that long. What UPnP saw open was this one.
  void TooLong(Socket s, MapWay way) {
    const auto end = way == MapWay::kPcp ? PcpRequest(nonce, options.local_ip, port, 0, 0) : PmpMapRequest(port, 0, 0);
    SendTo(s, {options.gateway, options.pcp_port}, end.data(), end.size());
    refused = too_long = true;
    already.reset();
  }

  // Asks until something opens the port or the time is up.
  void Search() {
    const Socket pcp = OpenUdp({options.local_ip, 0}), ssdp = OpenUdp({options.local_ip, 0});
    struct Close {
      Socket a, b;
      ~Close() {
        if (a != kNoSocket) CloseSocket(a);
        if (b != kNoSocket) CloseSocket(b);
      }
    } close{pcp, ssdp};
    const Endpoint router{options.gateway, options.pcp_port};
    if (ssdp != kNoSocket) {
      in_addr card{};
      card.s_addr = htonl(options.local_ip);
      setsockopt(ssdp, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&card), sizeof card);
    }

    const auto start = Clock::now();
    // PCP first; NAT-PMP, its forerunner on the same port, once PCP isn't understood or not answered.
    bool try_pmp = false, pcp_said_no = false;
    int pcp_sent = 0, pmp_sent = 0, ssdp_sent = 0;
    std::optional<uint32_t> pmp_ip;
    std::optional<PmpAnswer> pmp_map;
    std::vector<HttpPlace> tried;
    while (!stop) {
      const auto ms = std::chrono::duration_cast<Ms>(Clock::now() - start).count();
      if (ms >= 8000 && !already) return;
      if (ms >= 5000 && pcp_said_no && refused && !already) return;
      static constexpr int kAt[] = {0, 250, 750, 1750, 3750};
      if (pcp != kNoSocket && !pcp_said_no && pcp_sent < 5 && ms >= kAt[pcp_sent]) {
        ++pcp_sent;
        pcp_asked = true;
        const auto ask = PcpRequest(nonce, options.local_ip, port, port, options.lifetime_s);
        SendTo(pcp, router, ask.data(), ask.size());
      }
      if (pcp != kNoSocket && (try_pmp || ms >= 400) && !pmp_map && pmp_sent < 5 && ms >= kAt[pmp_sent]) {
        ++pmp_sent;
        pmp_asked = true;
        const auto address = PmpAddressRequest(), map = PmpMapRequest(port, port, options.lifetime_s);
        SendTo(pcp, router, address.data(), address.size());
        SendTo(pcp, router, map.data(), map.size());
      }
      if (ssdp != kNoSocket && ssdp_sent < 3 && ms >= ssdp_sent * 1000) {
        ++ssdp_sent;
        for (const char* what : {"urn:schemas-upnp-org:device:InternetGatewayDevice:1",
                                 "urn:schemas-upnp-org:device:InternetGatewayDevice:2", "upnp:rootdevice"}) {
          const std::string search = std::string("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\n") +
                                     "MX: 1\r\nST: " + what + "\r\n\r\n";
          // To the router alone as well: Windows' firewall can drop answers to a search over the whole network.
          SendTo(ssdp, {options.gateway, options.ssdp_port}, search.data(), search.size());
          if (options.multicast) SendTo(ssdp, {0xEFFFFFFA, 1900}, search.data(), search.size());
        }
      }

      PollEntry entries[2]{};
      entries[0].fd = pcp;
      entries[1].fd = ssdp;
      entries[0].events = entries[1].events = POLLIN;
      if (pcp != kNoSocket && ssdp != kNoSocket) {
        Poll(entries, 2, 20);
      } else {
        std::this_thread::sleep_for(Ms(20));
      }
      uint8_t data[4096];
      Endpoint from;
      for (int got; pcp != kNoSocket && (got = ReceiveFrom(pcp, data, sizeof data, &from)) >= 0;) {
        if (from != router) continue;
        pcp_port_spoke = true;
        if (const auto answer = ParsePcp(data, size_t(got), nonce, port)) {
          if (answer->result == 0 && answer->lifetime_s <= options.lifetime_s) {
            return Open(MapWay::kPcp, answer->outside, answer->lifetime_s);
          }
          if (answer->result == 0) TooLong(pcp, MapWay::kPcp);
          pcp_said_no = try_pmp = true;
          refused = refused || answer->result == 2;  // not authorized
          if (answer->result == 12) return Set({MapResult::kBehindOther, MapWay::kPcp, {}});  // the address isn't ours to it
        } else if (const auto pmp = ParsePmp(data, size_t(got), port)) {
          try_pmp = true;
          if (pmp->is_address) {
            if (pmp->result == 0) pmp_ip = pmp->ip;
          } else if (pmp->result == 0 && pmp->lifetime_s > options.lifetime_s) {
            TooLong(pcp, MapWay::kNatPmp);
            pmp_sent = 5;
          } else if (pmp->result == 0) {
            pmp_map = pmp;
          } else {
            refused = refused || pmp->result == 2;
          }
        }
      }
      // The port is open; the router's address follows, or not.
      if (pmp_map && (pmp_ip || ms >= 1000)) {
        return Open(MapWay::kNatPmp, {pmp_ip.value_or(0), pmp_map->outside}, pmp_map->lifetime_s);
      }
      if (already && Clock::now() - already_since >= Ms(1200)) {  // no answer came: renewed and closed the way it was asked for
        return Open(pcp_said_no ? MapWay::kNatPmp : MapWay::kPcp, *already, options.lifetime_s);
      }
      for (int got; ssdp != kNoSocket && !already && (got = ReceiveFrom(ssdp, data, sizeof data, &from)) >= 0;) {
        if (from.ip != options.gateway) continue;
        const auto place = ParseSsdpAnswer({reinterpret_cast<const char*>(data), size_t(got)});
        if (!place || place->ip != options.gateway || tried.size() >= 4) continue;
        if (std::any_of(tried.begin(), tried.end(), [&](const HttpPlace& t) { return t.port == place->port && t.path == place->path; })) {
          continue;
        }
        tried.push_back(*place);
        if (Upnp(*place)) return;
        if (already) break;
      }
    }
  }

  // The opened port again, before its time runs out. False: no answer, ask again soon. `outside` is 0 after it when the port
  // had to be closed.
  bool Renew(MapWay way) {
    if (way == MapWay::kUpnp) {
      const auto one = std::find_if(asked.begin(), asked.end(), [this](const Asked& a) { return a.outside == outside; });
      if (one == asked.end()) return true;
      // Too late (the PC slept, answers were lost): the port may be another PC's by now.
      if (Clock::now() >= one->ours_until) {
        const Rule rule = UpnpRule(one->service, outside, Ms(2000), Ending::kDrop);
        if (rule == Rule::kSilent) return false;
        if (rule == Rule::kSomebodys) {
          asked.erase(one);
          return true;
        }
      }
      return UpnpAdd(UpnpService(one->service), outside) >= 0;
    }
    const auto ask = way == MapWay::kPcp ? PcpRequest(nonce, options.local_ip, port, outside, options.lifetime_s)
                                         : PmpMapRequest(port, outside, options.lifetime_s);
    const Socket s = OpenUdp({options.local_ip, 0});
    if (s == kNoSocket) return false;
    bool answered = false;
    for (int i = 0; i < 40 && !answered && !stop; ++i) {
      if (i % 10 == 0) SendTo(s, {options.gateway, options.pcp_port}, ask.data(), ask.size());
      PollEntry entry{};
      entry.fd = s;
      entry.events = POLLIN;
      if (Poll(&entry, 1, 50) <= 0) continue;
      uint8_t data[1200];
      Endpoint from;
      const int got = ReceiveFrom(s, data, sizeof data, &from);
      if (got < 0 || from != Endpoint{options.gateway, options.pcp_port}) continue;
      answered = true;
      uint32_t granted = 0;
      if (const auto yes = ParsePcp(data, size_t(got), nonce, port); yes && yes->result == 0) granted = yes->lifetime_s;
      if (const auto yes = ParsePmp(data, size_t(got), port); yes && yes->result == 0 && !yes->is_address) granted = yes->lifetime_s;
      if (granted > options.lifetime_s) {
        TooLong(s, way);
        outside = 0;
        Set({MapResult::kRefused, way, {}});
      } else if (granted > 0) {
        lifetime_s = std::max(options.least_lifetime_s, granted);
      }
    }
    CloseSocket(s);
    return answered;
  }

  // Closes everything that was asked for, answered or not: also the way that lost, whose answer nobody read.
  void Close() {
    // PCP closes only what has this session's number, NAT-PMP only this PC's own port: safe without looking.
    const Endpoint router{options.gateway, options.pcp_port};
    const Socket s = pcp_asked || pmp_asked ? OpenUdp({options.local_ip, 0}) : kNoSocket;
    const auto tell = [&] {
      const auto pcp = PcpRequest(nonce, options.local_ip, port, 0, 0), pmp = PmpMapRequest(port, 0, 0);
      if (pcp_asked) SendTo(s, router, pcp.data(), pcp.size());
      if (pmp_asked) SendTo(s, router, pmp.data(), pmp.size());
    };
    if (s != kNoSocket) tell();
    for (const Asked& one : asked) {
      if (Clock::now() >= close_by) break;
      if (Clock::now() >= one.ours_until && UpnpRule(one.service, one.outside, Ms(500), Ending::kClosing) != Rule::kOurs) continue;
      Soap(one.service, "DeletePortMapping", UpnpPort(one.outside), Ms(500), Ending::kClosing);
    }
    if (s != kNoSocket) {
      // Once more, in case the first was lost: an answer to each says it wasn't.
      const int asks = int(pcp_asked) + int(pmp_asked);
      int answers = 0;
      const auto until = std::min(close_by, Clock::now() + Ms(pcp_port_spoke ? 120 : 20));
      while (answers < asks && Clock::now() < until) {
        PollEntry entry{};
        entry.fd = s;
        entry.events = POLLIN;
        uint8_t data[1200];
        Endpoint from;
        if (Poll(&entry, 1, 10) > 0 && ReceiveFrom(s, data, sizeof data, &from) >= 0 && from == router) ++answers;
      }
      if (answers < asks) tell();
      CloseSocket(s);
    }
  }

  void Run() {
    std::random_device random;
    for (auto& b : nonce) b = uint8_t(random());
    Search();
    std::unique_lock lock(mutex);
    if (now.result == MapResult::kSearching) now.result = refused ? MapResult::kRefused : MapResult::kNoAnswer;
    const MapWay way = outside != 0 ? now.way : MapWay::kNone;
    if (way == MapWay::kNone) {
      wake.wait(lock, [this] { return stop.load(); });
    } else {
      Ms wait{int64_t(lifetime_s) * 500};
      while (!wake.wait_for(lock, wait, [this] { return stop.load(); })) {
        lock.unlock();
        const bool answered = Renew(way);
        if (outside == 0) {
          lock.lock();
          wake.wait(lock, [this] { return stop.load(); });
          break;
        }
        wait = answered ? Ms(int64_t(lifetime_s) * 500) : std::min(Ms(30000), Ms(int64_t(lifetime_s) * 125));
        lock.lock();
      }
    }
    lock.unlock();
    Close();
  }
};

RouterPort::RouterPort(const Options& options, uint16_t port) : impl_(std::make_unique<Impl>()) {
  impl_->options = options;
  impl_->port = port;
  if (!StartSockets() || options.gateway == 0 || options.local_ip == 0 || port == 0) {
    impl_->now.result = MapResult::kNoAnswer;
    return;
  }
  impl_->thread = std::thread([impl = impl_.get()] { impl->Run(); });
}

RouterPort::~RouterPort() {
  {
    std::lock_guard lock(impl_->mutex);
    impl_->close_by = Clock::now() + kMostClosing;
    impl_->stop = true;
  }
  impl_->wake.notify_all();
  if (impl_->thread.joinable()) impl_->thread.join();
  StopSockets();
}

RouterMapping RouterPort::mapping() const {
  std::lock_guard lock(impl_->mutex);
  return impl_->now;
}

}  // namespace coop::net
