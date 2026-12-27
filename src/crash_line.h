// A crash of the add-on as one line on its output, "CRASH 0xC0000005 in name.dll+0x1234, reading 0x0, from a+0x1, b+0x2":
// Core of Light writes the add-on's lines into its log, so a player's report says where it was. Only module file names
// and offsets, no folders. Before (2026-12-21, the first test between two homes) a report only had the exit code.
#pragma once

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <cwchar>

namespace coop {

inline void DescribeAddress(DWORD64 address, char* out, size_t size) {
  HMODULE module = nullptr;
  wchar_t path[MAX_PATH] = L"";
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(address), &module) &&
      GetModuleFileNameW(module, path, MAX_PATH)) {
    const wchar_t* name = std::wcsrchr(path, L'\\');
    std::snprintf(out, size, "%ls+0x%llX", name ? name + 1 : path,
                  static_cast<unsigned long long>(address - reinterpret_cast<DWORD64>(module)));
  } else {
    std::snprintf(out, size, "0x%llX", static_cast<unsigned long long>(address));
  }
}

// Straight to the output's handle: the crashed thread may hold the locks of Say and stdout.
inline LONG WINAPI SayCrash(EXCEPTION_POINTERS* info) {
  const EXCEPTION_RECORD& record = *info->ExceptionRecord;
  char where[160], line[900], touched[64] = "";
  DescribeAddress(reinterpret_cast<DWORD64>(record.ExceptionAddress), where, sizeof(where));
  if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2) {
    const ULONG_PTR kind = record.ExceptionInformation[0];
    std::snprintf(touched, sizeof(touched), ", %s 0x%llX", kind == 0 ? "reading" : kind == 1 ? "writing" : "running",
                  static_cast<unsigned long long>(record.ExceptionInformation[1]));
  }
  const auto write = [](const char* text) {
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
  };
  std::snprintf(line, sizeof(line), "\nCRASH 0x%08lX in %s%s\n", record.ExceptionCode, where, touched);
  write(line);  // first, in case the walk below faults on a broken stack
#if defined(_M_X64)
  CONTEXT context = *info->ContextRecord;
  ULONG_PTR low = 0, high = 0;
  GetCurrentThreadStackLimits(&low, &high);
  size_t used = static_cast<size_t>(std::snprintf(line, sizeof(line), "CRASH from"));
  for (int i = 0; i < 12; ++i) {
    DWORD64 base = 0;
    if (PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &base, nullptr)) {
      void* handler_data = nullptr;
      DWORD64 frame = 0;
      RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &handler_data, &frame, nullptr);
    } else {
      if (context.Rsp < low || context.Rsp + 8 > high) break;  // a leaf function: its return address is on top
      context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
      context.Rsp += 8;
    }
    if (!context.Rip || context.Rsp < low || context.Rsp >= high) break;
    DescribeAddress(context.Rip, where, sizeof(where));
    const int n = std::snprintf(line + used, sizeof(line) - used, "%s %s", i ? "," : "", where);
    if (n < 0 || used + static_cast<size_t>(n) + 2 >= sizeof(line)) break;
    used += static_cast<size_t>(n);
  }
  line[used] = '\n';
  line[used + 1] = '\0';
  write(line);
#endif
  return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace coop
