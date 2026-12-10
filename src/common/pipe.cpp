#include "pipe.h"

#include <sddl.h>

#include "log.h"
#include "win_util.h"

namespace howdy::pipe {

namespace {

// Returns true when all `n` bytes were transferred.
bool Transfer(HANDLE h, bool read, void* buf, DWORD n, DWORD timeoutMs, HANDLE stop) {
  BYTE* p = static_cast<BYTE*>(buf);
  while (n) {
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    BOOL ok = read ? ReadFile(h, p, n, nullptr, &ov) : WriteFile(h, p, n, nullptr, &ov);
    if (!ok && GetLastError() != ERROR_IO_PENDING) { CloseHandle(ov.hEvent); return false; }
    HANDLE hs[2] = {ov.hEvent, stop};
    DWORD w = WaitForMultipleObjects(stop ? 2 : 1, hs, FALSE, timeoutMs);
    DWORD done = 0;
    bool good = false;
    if (w == WAIT_OBJECT_0) {
      good = GetOverlappedResult(h, &ov, &done, FALSE) != 0 && done > 0;
    } else {
      CancelIoEx(h, &ov);
      GetOverlappedResult(h, &ov, &done, TRUE);
    }
    CloseHandle(ov.hEvent);
    if (!good) return false;
    p += done;
    n -= done;
  }
  return true;
}

}  // namespace

HANDLE CreateServerInstance(const wchar_t* name, const wchar_t* sddl, bool first) {
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, nullptr))
    return INVALID_HANDLE_VALUE;
  SECURITY_ATTRIBUTES sa{sizeof sa, sd, FALSE};
  DWORD open = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0);
  HANDLE h = CreateNamedPipeW(name, open, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                              PIPE_UNLIMITED_INSTANCES, 64 * 1024, 64 * 1024, 0, &sa);
  LocalFree(sd);
  return h;
}

bool WaitForClient(HANDLE pipe, HANDLE stop) {
  OVERLAPPED ov{};
  ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!ov.hEvent) return false;
  BOOL ok = ConnectNamedPipe(pipe, &ov);
  DWORD err = GetLastError();
  bool connected = ok || err == ERROR_PIPE_CONNECTED;
  if (!connected && err == ERROR_IO_PENDING) {
    HANDLE hs[2] = {ov.hEvent, stop};
    if (WaitForMultipleObjects(2, hs, FALSE, INFINITE) == WAIT_OBJECT_0) {
      DWORD d;
      connected = GetOverlappedResult(pipe, &ov, &d, FALSE) != 0;
    } else {
      CancelIoEx(pipe, &ov);
      DWORD d;
      GetOverlappedResult(pipe, &ov, &d, TRUE);
    }
  }
  CloseHandle(ov.hEvent);
  return connected;
}

bool WriteMessage(HANDLE pipe, proto::Type type, const SecureBytes& payload, DWORD timeoutMs) {
  try {
    SecureBytes frame = proto::encode(type, payload);
    return Transfer(pipe, false, frame.data(), DWORD(frame.size()), timeoutMs, nullptr);
  } catch (...) {
    return false;
  }
}

bool ReadMessage(HANDLE pipe, proto::Message& out, DWORD timeoutMs, HANDLE stop) {
  uint8_t hdr[proto::kHeaderSize];
  if (!Transfer(pipe, true, hdr, sizeof hdr, timeoutMs, stop)) return false;
  proto::Type t;
  uint32_t len;
  if (!proto::parseHeader(hdr, t, len)) {
    HLOG_WARN("pipe: rejected malformed header");
    return false;
  }
  out.type = t;
  out.payload.assign(len, 0);
  return len == 0 || Transfer(pipe, true, out.payload.data(), len, timeoutMs, stop);
}

bool Acknowledge(HANDLE pipe, DWORD timeoutMs) {
  SecureBytes empty;
  return WriteMessage(pipe, proto::Type::Acknowledgement, empty, timeoutMs);
}

bool WaitForAcknowledgement(HANDLE pipe, DWORD timeoutMs, HANDLE stop) {
  proto::Message ack;
  return ReadMessage(pipe, ack, timeoutMs, stop) && ack.type == proto::Type::Acknowledgement && ack.payload.empty();
}

bool WriteMessageAndWaitForAcknowledgement(HANDLE pipe, proto::Type type, const SecureBytes& payload,
                                           DWORD timeoutMs, HANDLE stop) {
  return WriteMessage(pipe, type, payload, timeoutMs) && WaitForAcknowledgement(pipe, timeoutMs, stop);
}

bool PeerGone(HANDLE pipe) {
  DWORD avail = 0;
  return !PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr);
}

HANDLE Connect(const wchar_t* name, DWORD timeoutMs, bool requireSystemServer) {
  ULONGLONG deadline = GetTickCount64() + timeoutMs;
  for (;;) {
    HANDLE h = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      if (requireSystemServer) {
        ULONG pid = 0;
        if (!GetNamedPipeServerProcessId(h, &pid) || !win::ProcessIsSystem(pid)) {
          HLOG_WARN("pipe: server is not LocalSystem; refusing to talk to it");
          CloseHandle(h);
          return INVALID_HANDLE_VALUE;
        }
      }
      return h;
    }
    DWORD err = GetLastError();
    ULONGLONG now = GetTickCount64();
    if (err != ERROR_PIPE_BUSY || now >= deadline) return INVALID_HANDLE_VALUE;
    WaitNamedPipeW(name, DWORD(deadline - now));
  }
}

}  // namespace howdy::pipe
