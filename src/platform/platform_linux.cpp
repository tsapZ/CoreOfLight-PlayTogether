#include "platform/platform.h"

#include "platform/gamescope.h"

#include <dlfcn.h>
#include <execinfo.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <ucontext.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace coop::platform {
namespace {

// "libc+0x1234": the module's file name up to ".so" (the launcher's filter takes no word with more dots) and the
// offset in it, no folder.
void Describe(void* address, char* out, size_t size) {
  Dl_info info{};
  if (dladdr(address, &info) && info.dli_fname && info.dli_fbase) {
    const char* slash = std::strrchr(info.dli_fname, '/');
    const char* name = slash ? slash + 1 : info.dli_fname;
    const char* end = std::strstr(name, ".so");
    const int length = int(end ? size_t(end - name) : std::strlen(name));
    std::snprintf(out, size, "%.*s+0x%llX", length, name,
                  static_cast<unsigned long long>(static_cast<char*>(address) - static_cast<char*>(info.dli_fbase)));
  } else {
    std::snprintf(out, size, "0x%llX", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(address)));
  }
}

// Straight to the output: the crashed thread may hold the locks of Say and stdout.
void Write(const char* text) {
  for (size_t left = std::strlen(text); left > 0;) {
    const ssize_t put = write(STDOUT_FILENO, text, left);
    if (put <= 0) return;
    text += put;
    left -= size_t(put);
  }
}

// The same lines as crash_line.h's on Windows. Afterwards the signal's own action ends the program (a core dump where
// the system makes them).
void OnCrash(int signal_number, siginfo_t* info, void* context) {
  const char* name = signal_number == SIGSEGV   ? "SIGSEGV"
                     : signal_number == SIGBUS  ? "SIGBUS"
                     : signal_number == SIGILL  ? "SIGILL"
                     : signal_number == SIGFPE  ? "SIGFPE"
                                                : "SIGABRT";
  void* at = nullptr;
#if defined(__x86_64__)
  at = reinterpret_cast<void*>(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]);
#elif defined(__aarch64__)
  at = reinterpret_cast<void*>(static_cast<ucontext_t*>(context)->uc_mcontext.pc);
#endif
  char where[160], line[900], touched[64] = "";
  Describe(at, where, sizeof(where));
  if (signal_number == SIGSEGV || signal_number == SIGBUS) {
    std::snprintf(touched, sizeof(touched), ", touching 0x%llX",
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(info->si_addr)));
  }
  std::snprintf(line, sizeof(line), "\nCRASH %s in %s%s\n", name, where, touched);
  Write(line);  // first, in case the walk below faults on a broken stack
  void* frames[24];
  const int count = backtrace(frames, 24);
  int first = 0;  // this function and the signal's own frame come before the place it happened
  for (int i = 0; i < count; ++i) {
    if (frames[i] == at) first = i + 1;
  }
  size_t used = size_t(std::snprintf(line, sizeof(line), "CRASH from"));
  for (int i = first; i < count && i < first + 12; ++i) {
    Describe(frames[i], where, sizeof(where));
    const int n = std::snprintf(line + used, sizeof(line) - used, "%s %s", i > first ? "," : "", where);
    if (n < 0 || used + size_t(n) + 2 >= sizeof(line)) break;
    used += size_t(n);
  }
  line[used] = '\n';
  line[used + 1] = '\0';
  Write(line);
  signal(signal_number, SIG_DFL);
  raise(signal_number);
}

volatile std::sig_atomic_t g_told_to_end = 0;
void OnTerminate(int) { g_told_to_end = 1; }

}  // namespace

void EndWhenTold() {
  struct sigaction action{};
  action.sa_handler = OnTerminate;
  // Without SA_RESTART: a read that waits for a code gives up, which is the end of the input for main.cpp's ReadLine.
  action.sa_flags = SA_RESETHAND;
  sigemptyset(&action.sa_mask);
  sigaction(SIGTERM, &action, nullptr);
}

bool GameMode() { return UnderGamescope(std::getenv("XDG_CURRENT_DESKTOP"), std::getenv("GAMESCOPE_WAYLAND_DISPLAY")); }

void SayCrashes() {
  // Core of Light gone, its end of the pipe closed: a write then only fails, as on Windows.
  signal(SIGPIPE, SIG_IGN);
  void* frame = nullptr;
  backtrace(&frame, 1);  // loads what it needs now, not in the crash
  struct sigaction action{};
  action.sa_sigaction = OnCrash;
  action.sa_flags = SA_SIGINFO | SA_RESETHAND;
  sigemptyset(&action.sa_mask);
  for (const int signal_number : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) sigaction(signal_number, &action, nullptr);
}

// Only root may go above the others here, and a guest has no game beside it.
void RaisePriority() {}
void RaiseThreadPriority() {}

// Waits end when they should already; without this up to 50 microseconds late. Threads started later take it over.
void PreciseTimers() { prctl(PR_SET_TIMERSLACK, 1000); }

LocalTime Now() {
  timespec now{};
  clock_gettime(CLOCK_REALTIME, &now);
  tm t{};
  localtime_r(&now.tv_sec, &t);
  return {t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, int(now.tv_nsec / 1'000'000)};
}

std::filesystem::path ProgramFolder() {
  std::error_code ec;
  const std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", ec);
  return ec ? std::filesystem::path{} : exe.parent_path();
}

FILE* OpenForWriting(const std::filesystem::path& path) { return std::fopen(path.c_str(), "w"); }

std::string Utf8Argument(int index, char** argv) { return argv[index]; }

bool AskedToEnd(bool gone_too) {
  static std::string pending;
  static bool closed = false;
  if (g_told_to_end) return true;
  struct stat in{};
  if (fstat(STDIN_FILENO, &in) != 0 || !(S_ISFIFO(in.st_mode) || S_ISSOCK(in.st_mode))) return false;
  while (!closed) {
    pollfd wait{STDIN_FILENO, POLLIN, 0};
    if (poll(&wait, 1, 0) <= 0) break;
    char buf[256];
    const ssize_t got = read(STDIN_FILENO, buf, sizeof buf);
    if (got < 0 && errno == EINTR) continue;
    if (got < 0) break;
    if (got == 0) closed = true;
    pending.append(buf, size_t(got));
  }
  for (size_t nl; (nl = pending.find('\n')) != std::string::npos; pending.erase(0, nl + 1)) {
    std::string line = pending.substr(0, nl);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line == "END") return true;
  }
  return gone_too && closed;
}

void EndNow(int code) {
  std::fflush(nullptr);
  _exit(code);
}

}  // namespace coop::platform
