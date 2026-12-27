// A home router's port opening for the tests: PCP, NAT-PMP and UPnP on a loopback address (127.x.x.x), nothing of it leaves
// the PC. What it opens and closes goes to two callbacks (nat_world.h) and into its list.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "net/router_port.h"

namespace fake {

using coop::net::Endpoint;
using coop::net::MapWay;
using coop::net::PollEntry;
using coop::net::Socket;

struct RouterSetup {
  uint32_t ip = 0;             // where it listens (the gateway)
  uint32_t outside = 0;        // the address on the internet it tells
  bool pcp = false, pmp = false, upnp = false;
  bool refuse = false;         // speaks, but opens nothing
  bool only_for_good = false;  // UPnP error 725: no time limit, no port
  bool chunked = false;        // the web server's answers in chunks
  int taken = 0;               // the first this many UPnP ports are somebody else's (718)
  uint32_t lifetime_s = 0;     // grants less than asked for (0: what was asked)
  uint16_t outside_port = 0;   // opens this one instead of the one asked for
  std::string control = "/ctl/IPConn";  // the description's controlURL
  int answer_ms = 0;
  // Answers that get lost or come late, with the port open all the same.
  uint16_t pmp_outside_port = 0;  // NAT-PMP opens this one (0: outside_port)
  bool pcp_silent = false;
  int pcp_late_ms = 0;
  bool add_silent = false;        // UPnP
  int add_ms = 0;                 // UPnP: so long until the port is open and the answer goes out
  bool gives_away = false;        // UPnP: from the second time on no answer, and another PC has the port
  std::map<uint16_t, Endpoint> saved{};  // rules that were there before
  bool keeps_for_good = false;    // UPnP: takes the time limit, says yes and forgets it
  bool hides_lease = false;       // UPnP: its rules' entries say nothing about their time
  uint32_t least_s = 0;           // PCP, NAT-PMP: grants no less than this
  uint32_t least_later_s = 0;     // the same from the second time on
  int pmp_late_ms = 0, ssdp_late_ms = 0;
  bool names_pc = false;          // UPnP: its rules' entries have the PC's name in place of its address
  bool hides_port = false;        // UPnP: they don't have the PC's port
};

constexpr uint16_t kPcpPort = 15351, kSsdpPort = 19000, kHttpPort = 15000;

class Router {
 public:
  std::function<void(uint16_t outside, const Endpoint& inside)> on_open;
  std::function<void(uint16_t outside)> on_close;

  explicit Router(const RouterSetup& setup) : setup_(setup), open_(setup.saved) {
    pcp_ = coop::net::OpenUdp({setup.ip, kPcpPort});
    ssdp_ = coop::net::OpenUdp({setup.ip, kSsdpPort});
    http_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const int yes = 1;
#ifndef _WIN32
    setsockopt(http_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#endif
    (void)yes;
    const sockaddr_in at = coop::net::ToSockaddr({setup.ip, kHttpPort});
    ok = pcp_ != coop::net::kNoSocket && ssdp_ != coop::net::kNoSocket &&
         bind(http_, reinterpret_cast<const sockaddr*>(&at), sizeof at) == 0 && listen(http_, 8) == 0;
    if (!ok) std::printf("     the stand-in router can't open its sockets (%d)\n", coop::net::SocketError());
  }
  void Start() {
    thread_ = std::thread([this] { Run(); });
  }
  ~Router() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    for (const Socket s : {pcp_, ssdp_, http_}) {
      if (s != coop::net::kNoSocket) coop::net::CloseSocket(s);
    }
  }
  std::map<uint16_t, Endpoint> open_ports() const {
    std::lock_guard lock(mutex_);
    return open_;
  }
  size_t most_open() const {  // at the same time
    std::lock_guard lock(mutex_);
    return most_open_;
  }
  int opened() const { return opened_; }  // times a port was opened or renewed
  uint32_t last_lifetime() const { return last_lifetime_; }
  bool adding() const { return adding_; }  // it is at a port UPnP asked for

  bool ok = false;

 private:
  void Open(MapWay way, uint16_t outside, const Endpoint& inside, uint32_t lifetime) {
    {
      std::lock_guard lock(mutex_);
      lease_[outside] = lifetime;
      most_open_ = std::max(most_open_, open_.size() + (open_.count(outside) ? 0 : 1));
      open_[outside] = inside;
      by_[outside] = way;
    }
    ++opened_;
    last_lifetime_ = lifetime;
    if (on_open) on_open(outside, inside);
  }
  void Close(uint16_t outside) {
    {
      std::lock_guard lock(mutex_);
      open_.erase(outside);
    }
    if (on_close) on_close(outside);
  }
  // Only what was opened the same way: a test sees then which one was forgotten.
  void CloseInside(MapWay way, const Endpoint& inside) {
    for (const auto& [outside, to] : open_ports()) {
      if (to == inside && by_[outside] == way) Close(outside);
    }
  }
  std::optional<Endpoint> Has(uint16_t outside) const {
    std::lock_guard lock(mutex_);
    const auto it = open_.find(outside);
    return it == open_.end() ? std::nullopt : std::optional(it->second);
  }
  uint16_t Outside(uint16_t asked, uint16_t inside) const {
    return setup_.outside_port ? setup_.outside_port : asked ? asked : inside;
  }

  uint32_t Granted(uint32_t asked) const {
    if (asked == 0) return 0;
    return std::max(opened_ > 0 ? std::max(setup_.least_s, setup_.least_later_s) : setup_.least_s,
                    setup_.lifetime_s ? std::min(asked, setup_.lifetime_s) : asked);
  }

  void OnPcp(const uint8_t* data, size_t size, const Endpoint& from) {
    if (size == 60 && data[0] == 2 && data[1] == 1) {
      std::vector<uint8_t> out(data, data + size);
      if (!setup_.pcp) {
        if (!setup_.pmp) return;
        const uint8_t old[8] = {0, 0x80, 0, 1, 0, 0, 0, 0};  // "unsupported version", as a NAT-PMP router says it
        coop::net::SendTo(pcp_, from, old, sizeof old);
        return;
      }
      const uint32_t asked = uint32_t(data[4]) << 24 | uint32_t(data[5]) << 16 | uint32_t(data[6]) << 8 | data[7];
      const uint16_t inside = uint16_t(data[40] << 8 | data[41]), want = uint16_t(data[42] << 8 | data[43]);
      const uint32_t granted = Granted(asked);
      const uint16_t outside = Outside(want, inside);
      out[1] = 0x81;
      out[3] = setup_.refuse ? 2 : 0;
      for (int i = 0; i < 4; ++i) out[size_t(4 + i)] = uint8_t(granted >> (24 - 8 * i));
      out[42] = uint8_t(outside >> 8);
      out[43] = uint8_t(outside);
      for (int i = 0; i < 10; ++i) out[size_t(44 + i)] = 0;
      out[54] = out[55] = 0xFF;
      for (int i = 0; i < 4; ++i) out[size_t(56 + i)] = uint8_t(setup_.outside >> (24 - 8 * i));
      if (!setup_.refuse && asked == 0) CloseInside(MapWay::kPcp, {from.ip, inside});
      if (!setup_.refuse && asked != 0) Open(MapWay::kPcp, outside, {from.ip, inside}, granted);
      if (setup_.pcp_silent) return;
      later_.push_back({std::chrono::steady_clock::now() + std::chrono::milliseconds(asked ? setup_.pcp_late_ms : 0), pcp_, from, out});
      return;
    }
    if (!setup_.pmp || size < 2 || data[0] != 0) return;
    if (data[1] == 0) {
      uint8_t out[12] = {0, 128, 0, 0, 0, 0, 0, 1};
      for (int i = 0; i < 4; ++i) out[8 + i] = uint8_t(setup_.outside >> (24 - 8 * i));
      coop::net::SendTo(pcp_, from, out, sizeof out);
    } else if (data[1] == 1 && size == 12) {
      const uint16_t inside = uint16_t(data[4] << 8 | data[5]), want = uint16_t(data[6] << 8 | data[7]);
      const uint32_t asked = uint32_t(data[8]) << 24 | uint32_t(data[9]) << 16 | uint32_t(data[10]) << 8 | data[11];
      const uint32_t granted = Granted(asked);
      const uint16_t outside = setup_.pmp_outside_port ? setup_.pmp_outside_port : Outside(want, inside);
      uint8_t out[16] = {0, 129, 0, uint8_t(setup_.refuse ? 2 : 0), 0, 0, 0, 1};
      out[8] = data[4];
      out[9] = data[5];
      out[10] = uint8_t(outside >> 8);
      out[11] = uint8_t(outside);
      for (int i = 0; i < 4; ++i) out[12 + i] = uint8_t(granted >> (24 - 8 * i));
      if (!setup_.refuse && asked == 0) CloseInside(MapWay::kNatPmp, {from.ip, inside});
      if (!setup_.refuse && asked != 0) Open(MapWay::kNatPmp, outside, {from.ip, inside}, granted);
      later_.push_back({std::chrono::steady_clock::now() + std::chrono::milliseconds(asked ? setup_.pmp_late_ms : 0), pcp_, from,
                        std::vector<uint8_t>(out, out + sizeof out)});
    }
  }

  std::string Page(const std::string& body, int status = 200) const {
    std::string head = "HTTP/1.1 " + std::to_string(status) + (status == 200 ? " OK" : " Internal Server Error") +
                       "\r\nContent-Type: text/xml\r\nConnection: close\r\n";
    if (!setup_.chunked) return head + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    std::string out = head + "Transfer-Encoding: chunked\r\n\r\n";
    for (size_t at = 0; at < body.size(); at += 100) {
      const std::string part = body.substr(at, 100);
      char size[16];
      std::snprintf(size, sizeof size, "%zx\r\n", part.size());
      out += size + part + "\r\n";
    }
    return out + "0\r\n\r\n";
  }

  static std::string Fault(int code) {
    return "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body><s:Fault><faultcode>s:Client</faultcode>"
           "<faultstring>UPnPError</faultstring><detail><UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\"><errorCode>" +
           std::to_string(code) + "</errorCode></UPnPError></detail></s:Fault></s:Body></s:Envelope>";
  }

  std::string OnHttp(const std::string& request, uint32_t from_ip) {
    if (request.starts_with("GET /desc.xml ")) {
      return Page("<?xml version=\"1.0\"?><root xmlns=\"urn:schemas-upnp-org:device-1-0\"><device><deviceType>"
                  "urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType><serviceList><service><serviceType>"
                  "urn:schemas-upnp-org:service:Layer3Forwarding:1</serviceType><controlURL>/ctl/L3F</controlURL></service>"
                  "</serviceList><deviceList><device><deviceList><device><serviceList><service>\r\n<serviceType>"
                  "urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><serviceId>urn:upnp-org:serviceId:WANIPConn1"
                  "</serviceId><controlURL>" + setup_.control + "</controlURL><eventSubURL>/evt</eventSubURL></service>"
                  "</serviceList></device></deviceList></device></deviceList></device></root>");
    }
    if (!request.starts_with("POST /ctl/IPConn ")) return Page("", 404);
    if (request.find("#GetExternalIPAddress\"") != std::string::npos) {
      return Page("<s:Envelope><s:Body><u:GetExternalIPAddressResponse><NewExternalIPAddress>" + coop::net::IpText(setup_.outside) +
                  "</NewExternalIPAddress></u:GetExternalIPAddressResponse></s:Body></s:Envelope>");
    }
    const uint16_t outside = uint16_t(std::atoi(coop::net::XmlText(request, "NewExternalPort").c_str()));
    if (request.find("#GetSpecificPortMappingEntry\"") != std::string::npos) {
      const auto has = Has(outside);
      if (!has) return Page(Fault(714), 500);
      return Page("<s:Envelope><s:Body><u:GetSpecificPortMappingEntryResponse>" +
                  (setup_.hides_port ? "" : "<NewInternalPort>" + std::to_string(has->port) + "</NewInternalPort>") +
                  "<NewInternalClient>" + (setup_.names_pc ? "my-pc" : coop::net::IpText(has->ip)) + "</NewInternalClient><NewEnabled>1</NewEnabled>" +
                  (setup_.hides_lease ? "" : "<NewLeaseDuration>" + std::to_string(lease_[outside]) + "</NewLeaseDuration>") +
                  "</u:GetSpecificPortMappingEntryResponse></s:Body></s:Envelope>");
    }
    if (request.find("#DeletePortMapping\"") != std::string::npos) {  // whoever asks, whosever it is: many routers do
      Close(outside);
      return Page("<s:Envelope><s:Body><u:DeletePortMappingResponse/></s:Body></s:Envelope>");
    }
    if (request.find("#AddPortMapping\"") == std::string::npos) return Page(Fault(401), 500);
    if (setup_.refuse) return Page(Fault(606), 500);
    const uint32_t lifetime = uint32_t(std::atoi(coop::net::XmlText(request, "NewLeaseDuration").c_str()));
    if (setup_.only_for_good && lifetime != 0) return Page(Fault(725), 500);
    if (setup_.taken > 0) {
      --setup_.taken;
      return Page(Fault(718), 500);
    }
    const Endpoint inside{coop::net::ParseIp(coop::net::XmlText(request, "NewInternalClient")).value_or(0),
                          uint16_t(std::atoi(coop::net::XmlText(request, "NewInternalPort").c_str()))};
    if (inside.ip != from_ip) return Page(Fault(606), 500);  // as miniupnpd does it: for oneself only
    // Another PC's stays; one's own is replaced without a word, as the standard has it.
    if (const auto has = Has(outside); has && has->ip != inside.ip) return Page(Fault(718), 500);
    adding_ = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(setup_.add_ms));
    const bool gone = setup_.gives_away && opened_ > 0;
    Open(MapWay::kUpnp, outside, gone ? Endpoint{(inside.ip & 0xFFFFFF00) | 77, 1234} : inside, setup_.keeps_for_good ? 0 : lifetime);
    adding_ = false;
    if (setup_.add_silent || gone) return {};
    return Page("<s:Envelope><s:Body><u:AddPortMappingResponse/></s:Body></s:Envelope>");
  }

  void Serve() {
    sockaddr_in there{};
    coop::net::SocketLength length = sizeof there;
    const Socket s = accept(http_, reinterpret_cast<sockaddr*>(&there), &length);
    if (s == coop::net::kNoSocket) return;
    coop::net::ReceiveTimeout(s, 1000);
    std::string request;
    char buffer[2048];
    for (;;) {
      const size_t head = request.find("\r\n\r\n");
      if (head != std::string::npos) {
        const size_t at = request.find("Content-Length: ");
        const size_t body = at == std::string::npos ? 0 : size_t(std::atoi(request.c_str() + at + 16));
        if (request.size() >= head + 4 + body) break;
      }
      const int got = int(recv(s, buffer, sizeof buffer, 0));
      if (got <= 0) break;
      request.append(buffer, size_t(got));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(setup_.answer_ms));
    const std::string answer = OnHttp(request, coop::net::FromSockaddr(there).ip);
#ifdef _WIN32
    const int flags = 0;
#else
    const int flags = MSG_NOSIGNAL;  // who asked may be gone already
#endif
    // In two parts, as routers do.
    send(s, answer.data(), int(answer.size() / 2), flags);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    send(s, answer.data() + answer.size() / 2, int(answer.size() - answer.size() / 2), flags);
    coop::net::CloseSocket(s);
  }

  void Run() {
    while (!stop_) {
      PollEntry entries[3]{};
      entries[0].fd = pcp_;
      entries[1].fd = ssdp_;
      entries[2].fd = http_;
      for (auto& e : entries) e.events = POLLIN;
      std::erase_if(later_, [this](const Later& l) {
        if (std::chrono::steady_clock::now() < l.at) return false;
        coop::net::SendTo(l.by, l.to, l.data.data(), l.data.size());
        return true;
      });
      if (coop::net::Poll(entries, 3, 10) <= 0) continue;
      uint8_t data[2048];
      Endpoint from;
      for (int got; (got = coop::net::ReceiveFrom(pcp_, data, sizeof data, &from)) >= 0;) OnPcp(data, size_t(got), from);
      for (int got; (got = coop::net::ReceiveFrom(ssdp_, data, sizeof data, &from)) >= 0;) {
        if (!setup_.upnp || !std::string(reinterpret_cast<char*>(data), size_t(got)).starts_with("M-SEARCH * HTTP/1.1\r\n")) continue;
        const std::string answer = "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nST: upnp:rootdevice\r\nLocation: http://" +
                                   coop::net::IpText(setup_.ip) + ":" + std::to_string(kHttpPort) + "/desc.xml\r\n\r\n";
        later_.push_back({std::chrono::steady_clock::now() + std::chrono::milliseconds(setup_.ssdp_late_ms), ssdp_, from,
                          std::vector<uint8_t>(answer.begin(), answer.end())});
      }
      if (entries[2].revents) Serve();
    }
  }

  struct Later {
    std::chrono::steady_clock::time_point at;
    Socket by;
    Endpoint to;
    std::vector<uint8_t> data;
  };

  RouterSetup setup_;
  std::vector<Later> later_;
  Socket pcp_ = coop::net::kNoSocket, ssdp_ = coop::net::kNoSocket, http_ = coop::net::kNoSocket;
  std::thread thread_;
  std::atomic<bool> stop_{false}, adding_{false};
  std::atomic<int> opened_{0};
  std::atomic<uint32_t> last_lifetime_{0};
  mutable std::mutex mutex_;
  std::map<uint16_t, Endpoint> open_;  // (mutex_)
  size_t most_open_ = 0;               // (mutex_)
  std::map<uint16_t, MapWay> by_;      // the router's thread's
  std::map<uint16_t, uint32_t> lease_;  // seconds, 0 for good
};

}  // namespace fake
