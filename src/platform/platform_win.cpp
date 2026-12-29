#include "platform/platform.h"

#include <windows.h>
#include <shellapi.h>
#include <timeapi.h>

#include <algorithm>

#include "crash_line.h"

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "shell32.lib")

namespace coop::platform {

void SayCrashes() { SetUnhandledExceptionFilter(coop::SayCrash); }

// The add-on above the game (2026-12-14): in some test runs beside a WSL build the host's frame loop lost the CPU for
// 140 to 230 ms at a time and fell seconds behind. The cause stayed unknown (34 runs afterwards had no stall, at either
// priority), so this is a precaution: when the host's PC is busy, the frame loop should be the last to wait. The
// add-on's own work per frame is small (the encoder runs on the GPU), so the game loses little.
void RaisePriority() { SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS); }

void RaiseThreadPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); }

// Every wait in this program (the host's frame tick, the guest's resend wait, --line-delay) is a sleep or a condition
// variable wait, and Windows ends those on its timer tick: 15.6 ms unless the process asks for less (2026-12-14: the
// delay series' one-way waits came out at whole ticks, 15 ms as 31 and 50 ms as 63, so a 60 fps tick woke 15.6 or
// 31.2 ms apart). 1 ms for this process only (per process since Windows 10 2004; a little more power, as every game
// asks for the same), kept while the window is hidden or minimized: Windows 11 drops the request then unless the
// process opts out of timer throttling. Both calls only ask; on an older Windows the second one fails and nothing
// else changes.
void PreciseTimers() {
  timeBeginPeriod(1);
  PROCESS_POWER_THROTTLING_STATE state{};
  state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
  state.StateMask = 0;  // in the mask, not set: never throttle the timer resolution
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
}

LocalTime Now() {
  SYSTEMTIME t;
  GetLocalTime(&t);
  return {t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds};
}

std::filesystem::path ProgramFolder() {
  wchar_t exe[MAX_PATH] = {};
  if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return {};
  return std::filesystem::path(exe).parent_path();
}

FILE* OpenForWriting(const std::filesystem::path& path) { return _wfopen(path.c_str(), L"w"); }

// main's own arguments are in the PC's code page, where a user name's umlaut isn't UTF-8 (and a letter the code page
// doesn't have is lost).
std::string Utf8Argument(int index, char**) {
  int count = 0;
  std::string out;
  if (LPWSTR* const all = CommandLineToArgvW(GetCommandLineW(), &count)) {
    if (index < count) {
      const int size = WideCharToMultiByte(CP_UTF8, 0, all[index], -1, nullptr, 0, nullptr, nullptr);
      if (size > 1) {
        out.resize(size_t(size) - 1);
        WideCharToMultiByte(CP_UTF8, 0, all[index], -1, out.data(), size, nullptr, nullptr);
      }
    }
    LocalFree(all);
  }
  return out;
}

bool AskedToEnd(bool gone_too) {
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
  if (!in || GetFileType(in) != FILE_TYPE_PIPE) return false;
  static std::string pending;
  DWORD waiting = 0;
  while (PeekNamedPipe(in, nullptr, 0, nullptr, &waiting, nullptr) && waiting > 0) {
    char buf[256];
    DWORD got = 0;
    if (!ReadFile(in, buf, std::min<DWORD>(waiting, sizeof buf), &got, nullptr) || got == 0) break;
    pending.append(buf, got);
  }
  for (size_t nl; (nl = pending.find('\n')) != std::string::npos; pending.erase(0, nl + 1)) {
    std::string line = pending.substr(0, nl);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line == "END") return true;
  }
  return gone_too && !PeekNamedPipe(in, nullptr, 0, nullptr, &waiting, nullptr) && GetLastError() == ERROR_BROKEN_PIPE;
}

void EndWhenTold() {}
bool GameMode() { return false; }

void EndNow(int code) {
  std::fflush(nullptr);
  TerminateProcess(GetCurrentProcess(), UINT(code));
  for (;;) Sleep(INFINITE);  // never reached: the process is gone
}

}  // namespace coop::platform
