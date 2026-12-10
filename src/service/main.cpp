// howdy_service.exe - SYSTEM service. Idle until the Credential Provider asks for a scan while a
// session is locked / at sign-in. Run with --console to debug in a terminal (as SYSTEM or admin).
#include <windows.h>
#include <wtsapi32.h>

#include <atomic>
#include <cstdio>
#include <cwchar>
#include <thread>
#include <vector>

#include "../common/log.h"
#include "../common/pipe.h"
#include "../common/win_util.h"
#include "admin.h"
#include "auth.h"

using namespace howdy;

namespace {

constexpr wchar_t kServiceName[] = L"HowdyForWindows";
SERVICE_STATUS_HANDLE g_ssh = nullptr;
SERVICE_STATUS g_ss{};
HANDLE g_stop = nullptr;
Store g_store;
ModelHost g_host;
std::atomic<int> g_active{0};

void SetState(DWORD state, DWORD wait = 0) {
  g_ss.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  g_ss.dwCurrentState = state;
  g_ss.dwControlsAccepted = state == SERVICE_START_PENDING ? 0 : (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE);
  g_ss.dwWaitHint = wait;
  if (g_ssh) SetServiceStatus(g_ssh, &g_ss);
}

bool ClientIsAllowedLogonUi(DWORD pid) {
  if (!win::ProcessIsSystem(pid)) return false;
#ifdef HOWDY_ENABLE_TEST_SOURCES
  return true;  // dev builds: any SYSTEM client (e.g. psexec -s test tool)
#else
  wchar_t sys[MAX_PATH];
  UINT n = GetSystemDirectoryW(sys, MAX_PATH);
  if (!n || n >= MAX_PATH) return false;
  return win::PathEqualsNoCase(win::ProcessImagePath(pid), std::wstring(sys, n) + L"\\LogonUI.exe");
#endif
}

void HandleAuthConnection(HANDLE h, Authenticator& auth) {
  ULONG pid = 0, sid = 0;
  if (!GetNamedPipeClientProcessId(h, &pid) || !GetNamedPipeClientSessionId(h, &sid)) return;
  if (!ClientIsAllowedLogonUi(pid)) {
    HLOG_WARN("auth pipe: rejected client pid %lu (not LogonUI.exe as SYSTEM)", pid);
    return;
  }
  proto::Message m;
  if (!pipe::ReadMessage(h, m, 3000, g_stop)) return;
  try {
    proto::Reader r(m.payload.data(), m.payload.size());
    if (m.type == proto::Type::AuthRequest) {
      AuthContext ctx;
      ctx.sessionId = sid;
      ctx.scenario = int(r.u32());
      auto notify = [&](proto::Status s) {
        proto::Writer w;
        w.u32(uint32_t(s));
        pipe::WriteMessage(h, proto::Type::AuthStatus, w.buf, 1000);
      };
      auto cancelled = [&] { return pipe::PeerGone(h) || WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0; };
      AuthResult res = auth.run(ctx, notify, cancelled);
      proto::Writer w;
      if (res.status == proto::Status::Success) {
        w.wstr(res.domain);
        w.wstr(res.user);
        w.wstr(res.password);  // the only place a password crosses a process boundary (SYSTEM-only pipe)
        pipe::WriteMessage(h, proto::Type::AuthSuccess, w.buf, 2000);
      } else {
        w.u32(uint32_t(res.status));
        pipe::WriteMessage(h, proto::Type::AuthFailure, w.buf, 2000);
      }
      // `w`, `res.password` are zeroed by their allocators when they go out of scope.
    } else if (m.type == proto::Type::CredentialRejected) {
      std::wstring domain = r.wstr(), user = r.wstr();
      uint32_t nt = r.u32();
      if (nt == 0xC000006Au) {  // STATUS_WRONG_PASSWORD: stop submitting this password to avoid account lockout
        g_store.setStale(domain, user, true);
        HLOG_WARN("Windows rejected the stored password for %ls\\%ls; face unlock paused for that user", domain.c_str(), user.c_str());
      }
    }
  } catch (const std::exception& e) {
    HLOG_WARN("auth pipe: malformed request (%s)", e.what());
  }
}

void ServePipe(const wchar_t* name, const wchar_t* sddl, bool isAuth, Authenticator* auth) {
  bool first = true;
  while (WaitForSingleObject(g_stop, 0) != WAIT_OBJECT_0) {
    HANDLE h = pipe::CreateServerInstance(name, sddl, first);
    if (h == INVALID_HANDLE_VALUE) {
      HLOG_ERROR("cannot create pipe %ls (error %lu)", name, GetLastError());
      if (WaitForSingleObject(g_stop, 2000) == WAIT_OBJECT_0) return;
      continue;
    }
    first = false;
    if (!pipe::WaitForClient(h, g_stop)) { CloseHandle(h); continue; }
    if (g_active.fetch_add(1) >= 4) { g_active.fetch_sub(1); DisconnectNamedPipe(h); CloseHandle(h); continue; }
    std::thread([h, isAuth, auth] {
      if (isAuth) {
        HandleAuthConnection(h, *auth);
      } else {
        proto::Message m;
        if (pipe::ReadMessage(h, m, 5000, g_stop)) HandleAdminRequest(h, m, g_store);
      }
      FlushFileBuffers(h);
      DisconnectNamedPipe(h);
      CloseHandle(h);
      g_active.fetch_sub(1);
    }).detach();
  }
}

void OnLock() {
  Config cfg = Config::load(win::ConfigPath());
  if (!cfg.unlock_enabled) return;
  std::thread([cfg] {  // warm the models so the first scan is fast; the camera stays closed
    std::string err;
    g_host.acquire(cfg, err);
  }).detach();
}

int RunService(bool console) {
  log::init("service");
  HLOG_INFO("howdy_service starting (%s)", console ? "console" : "service");
  std::string err;
  if (!g_store.init(err)) { HLOG_ERROR("store init failed: %s", err.c_str()); return 1; }
  Authenticator auth(g_host, g_store);
  std::thread authT(ServePipe, proto::kAuthPipeName, proto::kAuthPipeSddl, true, &auth);
  std::thread adminT(ServePipe, proto::kAdminPipeName, proto::kAdminPipeSddl, false, nullptr);
  std::thread janitor([] {
    while (WaitForSingleObject(g_stop, 5000) == WAIT_TIMEOUT) g_host.releaseIfIdle(30000);
  });
  if (!console) SetState(SERVICE_RUNNING);
  WaitForSingleObject(g_stop, INFINITE);
  HLOG_INFO("howdy_service stopping");
  authT.join();
  adminT.join();
  janitor.join();
  for (int i = 0; i < 50 && g_active > 0; ++i) Sleep(100);
  return 0;
}

DWORD WINAPI CtrlHandler(DWORD ctrl, DWORD evt, LPVOID, LPVOID) {
  switch (ctrl) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
      SetState(SERVICE_STOP_PENDING, 10000);
      SetEvent(g_stop);
      return NO_ERROR;
    case SERVICE_CONTROL_SESSIONCHANGE:
      if (evt == WTS_SESSION_LOCK) OnLock();
      return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
      return NO_ERROR;
  }
  return ERROR_CALL_NOT_IMPLEMENTED;
}

void WINAPI ServiceMain(DWORD, LPWSTR*) {
  g_ssh = RegisterServiceCtrlHandlerExW(kServiceName, CtrlHandler, nullptr);
  if (!g_ssh) return;
  SetState(SERVICE_START_PENDING, 5000);
  int rc = RunService(false);
  g_ss.dwWin32ExitCode = rc ? ERROR_SERVICE_SPECIFIC_ERROR : NO_ERROR;
  g_ss.dwServiceSpecificExitCode = DWORD(rc);
  SetState(SERVICE_STOPPED);
}

BOOL WINAPI ConsoleCtrl(DWORD) { SetEvent(g_stop); return TRUE; }

}  // namespace

int wmain(int argc, wchar_t** argv) {
  g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (argc > 1 && wcscmp(argv[1], L"--console") == 0) {
    SetConsoleCtrlHandler(ConsoleCtrl, TRUE);
    return RunService(true);
  }
  SERVICE_TABLE_ENTRYW table[] = {{const_cast<LPWSTR>(kServiceName), ServiceMain}, {nullptr, nullptr}};
  if (!StartServiceCtrlDispatcherW(table)) {
    fwprintf(stderr, L"howdy_service must be started by the Service Control Manager (or run with --console).\n");
    return 1;
  }
  return 0;
}
