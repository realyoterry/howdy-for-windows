#pragma once
// Named-pipe plumbing (overlapped I/O with timeouts and a stop event).
#ifndef _WIN32
#error "Windows only"
#endif
#include <windows.h>

#include "protocol.h"

namespace howdy::pipe {

// ---- server side ----
// Creates one pipe instance with the given SDDL. `first` adds FILE_FLAG_FIRST_PIPE_INSTANCE so a
// pre-existing (squatted) pipe of the same name makes creation fail instead of being adopted.
// Remote clients are always rejected. A NULL DACL is never used.
HANDLE CreateServerInstance(const wchar_t* name, const wchar_t* sddl, bool first);
// Waits for a client. Returns false if `stop` was signalled or on error.
bool WaitForClient(HANDLE pipe, HANDLE stop);

// ---- shared ----
bool WriteMessage(HANDLE pipe, proto::Type type, const SecureBytes& payload, DWORD timeoutMs = 3000);
bool ReadMessage(HANDLE pipe, proto::Message& out, DWORD timeoutMs, HANDLE stop = nullptr);
bool Acknowledge(HANDLE pipe, DWORD timeoutMs = 1000);
bool WaitForAcknowledgement(HANDLE pipe, DWORD timeoutMs, HANDLE stop = nullptr);
bool WriteMessageAndWaitForAcknowledgement(HANDLE pipe, proto::Type type, const SecureBytes& payload,
                                          DWORD timeoutMs, HANDLE stop = nullptr);
bool PeerGone(HANDLE pipe);  // true once the other side closed

// ---- client side ----
// Connects with SECURITY_ANONYMOUS impersonation level so the server can never impersonate us.
// If requireSystemServer is set, the server process must be running as LocalSystem.
HANDLE Connect(const wchar_t* name, DWORD timeoutMs, bool requireSystemServer);

}  // namespace howdy::pipe
