#pragma once
#include <windows.h>
#include <wtsapi32.h>

#include <string>

namespace howdy {

struct SessionInfo {
  bool locked = false;
  std::wstring user, domain;  // empty user = nobody signed in (sign-in screen)
};

inline bool QuerySession(DWORD sid, SessionInfo& out) {
  LPWSTR s = nullptr;
  DWORD n = 0;
  if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, sid, WTSUserName, &s, &n) && s) out.user = s;
  WTSFreeMemory(s);
  s = nullptr;
  if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, sid, WTSDomainName, &s, &n) && s) out.domain = s;
  WTSFreeMemory(s);
  WTSINFOEXW* ex = nullptr;
  bool ok = false;
  if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, sid, WTSSessionInfoEx, reinterpret_cast<LPWSTR*>(&ex), &n) && ex) {
    ok = ex->Level == 1;
    if (ok) out.locked = ex->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
  }
  WTSFreeMemory(ex);
  return ok;
}

}  // namespace howdy
