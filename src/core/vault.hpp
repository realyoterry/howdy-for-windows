#pragma once
#include <string>

namespace winhowdy::vault {

struct StoredCredential {
    std::wstring domain;
    std::wstring username;
    std::wstring password;
};

// Saves credentials encrypted with Windows DPAPI (LocalMachine scope)
// so WinHowdyCP.dll running as SYSTEM on LogonUI can decrypt them after restart.
bool SaveCredential(const std::wstring& domain,
                    const std::wstring& username,
                    const std::wstring& password,
                    std::wstring* errorOut = nullptr);

// Loads and decrypts credentials. Returns true if valid.
bool LoadCredential(StoredCredential& out, std::wstring* errorOut = nullptr);

// Returns true if a vault file exists and is non-empty.
bool HasCredential();

// Securely removes the stored vault file.
bool ClearCredential();

// Best-effort helper to get current user's domain, username, and SID string.
bool GetCurrentUserIdentity(std::wstring& domain, std::wstring& username, std::wstring& sid);

} // namespace winhowdy::vault
