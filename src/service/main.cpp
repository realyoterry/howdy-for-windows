// howdy_service.exe - SYSTEM service. Idle until the Credential Provider asks for a scan while a
// session is locked / at sign-in. Run with --console to debug in a terminal (as SYSTEM or admin).
#include <windows.h>
#include <wtsapi32.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cwchar>
#include <mutex>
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
std::mutex g_statusMutex;
HANDLE g_stop = nullptr;
Store g_store;
ModelHost g_host;
std::atomic<int> g_active{0};
std::mutex g_workerMutex;
std::condition_variable g_workerCv;
int g_workerCount = 0;
bool g_stopping = false;

bool ReserveWorker() {
  std::lock_guard<std::mutex> lk(g_workerMutex);
  if (g_stopping) return false;
  ++g_workerCount;
  return true;
}

void ReleaseWorker() {
  {
    std::lock_guard<std::mutex> lk(g_workerMutex);
    --g_workerCount;
  }
  g_workerCv.notify_all();
}

void SetState(DWORD state, DWORD wait = 0) {
  std::lock_guard<std::mutex> lk(g_statusMutex);
  g_ss.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  g_ss.dwCurrentState = state;
  if (state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING) ++g_ss.dwCheckPoint;
  else g_ss.dwCheckPoint = 0;
  g_ss.dwControlsAccepted = state == SERVICE_RUNNING
                                ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE)
                                : 0;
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
      uint32_t scenario = r.u32();
      uint32_t reserved = r.u32();
      if ((scenario != 1 && scenario != 2) || reserved != 0 || r.remaining() != 0) {
        proto::Writer w;
        w.u32(uint32_t(proto::Status::NotAllowed));
        pipe::WriteMessageAndWaitForAcknowledgement(h, proto::Type::AuthFailure, w.buf, 1000, g_stop);
        return;
      }
      AuthContext ctx;
      ctx.sessionId = sid;
      ctx.scenario = int(scenario);
      auto notify = [&](proto::Status s) {
        proto::Writer w;
        w.u32(uint32_t(s));
        pipe::WriteMessageAndWaitForAcknowledgement(h, proto::Type::AuthStatus, w.buf, 1000, g_stop);
      };
      auto cancelled = [&] { return pipe::PeerGone(h) || WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0; };
      AuthResult res = auth.run(ctx, notify, cancelled);
      proto::Writer w;
      if (res.status == proto::Status::Success) {
        w.wstr(res.domain);
        w.wstr(res.user);
        w.wstr(res.password);  // the only place a password crosses a process boundary (SYSTEM-only pipe)
        pipe::WriteMessageAndWaitForAcknowledgement(h, proto::Type::AuthSuccess, w.buf, 2000, g_stop);
      } else {
        w.u32(uint32_t(res.status));
        pipe::WriteMessageAndWaitForAcknowledgement(h, proto::Type::AuthFailure, w.buf, 2000, g_stop);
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
    if (g_active.fetch_add(1) >= 4) {
      g_active.fetch_sub(1);
      DisconnectNamedPipe(h);
      CloseHandle(h);
      continue;
    }
    if (!ReserveWorker()) {
      g_active.fetch_sub(1);
      DisconnectNamedPipe(h);
      CloseHandle(h);
      continue;
    }
    try {
      std::thread([h, isAuth, auth] {
        try {
          if (isAuth) {
            HandleAuthConnection(h, *auth);
          } else {
            proto::Message m;
            if (pipe::ReadMessage(h, m, 5000, g_stop)) {
              HandleAdminRequest(h, m, g_store);
              pipe::WaitForAcknowledgement(h, 5000, g_stop);
            }
          }
        } catch (const std::exception& e) {
          HLOG_ERROR("pipe worker failed: %s", e.what());
        } catch (...) {
          HLOG_ERROR("pipe worker failed with an unknown exception");
        }
        DisconnectNamedPipe(h);
        CloseHandle(h);
        g_active.fetch_sub(1);
        ReleaseWorker();
      }).detach();
    } catch (const std::exception& e) {
      HLOG_ERROR("cannot start pipe worker: %s", e.what());
      DisconnectNamedPipe(h);
      CloseHandle(h);
      g_active.fetch_sub(1);
      ReleaseWorker();
    }
  }
}

void OnLock() {
  bool reserved = false;
  try {
    Config cfg = Config::load(win::ConfigPath());
    if (!cfg.unlock_enabled || !(reserved = ReserveWorker())) return;
    std::thread([cfg] {
      try {
        std::string err;
        g_host.acquire(cfg, err);
      } catch (const std::exception& e) {
        HLOG_ERROR("model warm-up failed: %s", e.what());
      } catch (...) {
        HLOG_ERROR("model warm-up failed with an unknown exception");
      }
      ReleaseWorker();
    }).detach();
    reserved = false;
  } catch (const std::exception& e) {
    HLOG_ERROR("cannot start model warm-up: %s", e.what());
    if (reserved) ReleaseWorker();
  } catch (...) {
    HLOG_ERROR("cannot start model warm-up due to an unknown error");
    if (reserved) ReleaseWorker();
  }
}

int RunService(bool console) {
  log::init("service");
  HLOG_INFO("howdy_service starting (%s)", console ? "console" : "service");
  std::string err;
  if (!g_store.init(err)) { HLOG_ERROR("store init failed: %s", err.c_str()); return 1; }
  Authenticator auth(g_host, g_store);
  std::thread authT, adminT, janitor;
  try {
    authT = std::thread(ServePipe, proto::kAuthPipeName, proto::kAuthPipeSddl, true, &auth);
    adminT = std::thread(ServePipe, proto::kAdminPipeName, proto::kAdminPipeSddl, false, nullptr);
    janitor = std::thread([] {
      while (WaitForSingleObject(g_stop, 5000) == WAIT_TIMEOUT) g_host.releaseIfIdle(30000);
    });
  } catch (const std::exception& e) {
    HLOG_ERROR("cannot start service workers: %s", e.what());
    {
      std::lock_guard<std::mutex> lk(g_workerMutex);
      g_stopping = true;
    }
    SetEvent(g_stop);
    if (authT.joinable()) authT.join();
    if (adminT.joinable()) adminT.join();
    if (janitor.joinable()) janitor.join();
    std::unique_lock<std::mutex> lk(g_workerMutex);
    g_workerCv.wait(lk, [] { return g_workerCount == 0; });
    return 1;
  } catch (...) {
    HLOG_ERROR("cannot start service workers due to an unknown error");
    {
      std::lock_guard<std::mutex> lk(g_workerMutex);
      g_stopping = true;
    }
    SetEvent(g_stop);
    if (authT.joinable()) authT.join();
    if (adminT.joinable()) adminT.join();
    if (janitor.joinable()) janitor.join();
    std::unique_lock<std::mutex> lk(g_workerMutex);
    g_workerCv.wait(lk, [] { return g_workerCount == 0; });
    return 1;
  }
  if (!console) SetState(SERVICE_RUNNING);
  WaitForSingleObject(g_stop, INFINITE);
  {
    std::lock_guard<std::mutex> lk(g_workerMutex);
    g_stopping = true;
  }
  HLOG_INFO("howdy_service stopping");
  authT.join();
  adminT.join();
  janitor.join();
  std::unique_lock<std::mutex> lk(g_workerMutex);
  while (g_workerCount != 0) {
    g_workerCv.wait_for(lk, std::chrono::seconds(1));
    if (!console && g_workerCount != 0) SetState(SERVICE_STOP_PENDING, 10000);
  }
  return 0;
}

DWORD WINAPI CtrlHandler(DWORD ctrl, DWORD evt, LPVOID, LPVOID) {
  switch (ctrl) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
      SetState(SERVICE_STOP_PENDING, 10000);
      {
        std::lock_guard<std::mutex> lk(g_workerMutex);
        g_stopping = true;
      }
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
  if (!g_stop) {
    fwprintf(stderr, L"Could not create service stop event (error %lu).\n", GetLastError());
    return 1;
  }
  if (argc > 1 && wcscmp(argv[1], L"--console") == 0) {
    SetConsoleCtrlHandler(ConsoleCtrl, TRUE);
    int rc = RunService(true);
    CloseHandle(g_stop);
    return rc;
  }
  SERVICE_TABLE_ENTRYW table[] = {{const_cast<LPWSTR>(kServiceName), ServiceMain}, {nullptr, nullptr}};
  if (!StartServiceCtrlDispatcherW(table)) {
    fwprintf(stderr, L"howdy_service must be started by the Service Control Manager (or run with --console).\n");
    CloseHandle(g_stop);
    return 1;
  }
  CloseHandle(g_stop);
  return 0;
}
