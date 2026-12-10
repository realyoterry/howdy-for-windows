#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

#include "win_util.h"

namespace howdy::log {
namespace {
std::mutex g_mu;
std::wstring g_path;
}  // namespace

void init(const char* name) {
  std::lock_guard<std::mutex> lk(g_mu);
  auto dir = win::DataDir() / L"logs";
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  g_path = (dir / (win::Widen(name) + L".log")).wstring();
}

void write(const char* level, const char* fmt, ...) {
  char msg[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);

  SYSTEMTIME st;
  GetLocalTime(&st);
  char line[1200];
  int n = snprintf(line, sizeof line, "%04u-%02u-%02u %02u:%02u:%02u.%03u [%u:%u] %-5s %s\r\n", st.wYear, st.wMonth,
                   st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, GetCurrentProcessId(),
                   GetCurrentThreadId(), level, msg);
  OutputDebugStringA(line);
  std::lock_guard<std::mutex> lk(g_mu);
  if (g_path.empty()) return;
  WIN32_FILE_ATTRIBUTE_DATA fa;
  if (GetFileAttributesExW(g_path.c_str(), GetFileExInfoStandard, &fa) && fa.nFileSizeLow > (1u << 20)) {
    std::wstring old = g_path + L".1";
    MoveFileExW(g_path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
  }
  HANDLE f = CreateFileW(g_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return;
  DWORD w;
  WriteFile(f, line, DWORD(n > 0 ? n : 0), &w, nullptr);
  CloseHandle(f);
}

}  // namespace howdy::log
