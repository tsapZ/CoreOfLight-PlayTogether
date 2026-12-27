// The few things Windows' and Linux' sockets do differently, for net/game_link.cpp, direct_route.cpp and their tests.
// Everything else (socket, bind, sendto, recvfrom, inet_pton) is called the same on both.
#pragma once

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace coop::net {

#ifdef _WIN32

using Socket = SOCKET;
using SocketLength = int;
using PollEntry = WSAPOLLFD;
constexpr Socket kNoSocket = INVALID_SOCKET;

inline bool StartSockets() {
  WSADATA data;
  return WSAStartup(MAKEWORD(2, 2), &data) == 0;
}
inline void StopSockets() { WSACleanup(); }
inline void CloseSocket(Socket s) { closesocket(s); }
inline int SocketError() { return WSAGetLastError(); }
inline void DontBlock(Socket s) {
  u_long nonblocking = 1;
  ioctlsocket(s, FIONBIO, &nonblocking);
}
// A packet to somebody who isn't there yet is no error on this socket.
inline void IgnoreUnreachable(Socket s) {
  constexpr DWORD kReportUnreachable = _WSAIOW(IOC_VENDOR, 12);  // SIO_UDP_CONNRESET
  BOOL report = FALSE;
  DWORD returned = 0;
  WSAIoctl(s, kReportUnreachable, &report, sizeof(report), nullptr, 0, &returned, nullptr, nullptr);
}
inline int Poll(PollEntry* entries, size_t count, int ms) { return WSAPoll(entries, ULONG(count), ms); }
inline void ReceiveTimeout(Socket s, int ms) {
  const DWORD wait = DWORD(ms);
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof(wait));
}

#else

using Socket = int;
using SocketLength = socklen_t;
using PollEntry = pollfd;
constexpr Socket kNoSocket = -1;

inline bool StartSockets() { return true; }
inline void StopSockets() {}
inline void CloseSocket(Socket s) { close(s); }
inline int SocketError() { return errno; }
inline void DontBlock(Socket s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
// Linux says it only on connected UDP sockets.
inline void IgnoreUnreachable(Socket) {}
inline int Poll(PollEntry* entries, size_t count, int ms) { return poll(entries, nfds_t(count), ms); }
inline void ReceiveTimeout(Socket s, int ms) {
  const timeval wait{ms / 1000, suseconds_t(ms % 1000) * 1000};
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
}

#endif

}  // namespace coop::net
