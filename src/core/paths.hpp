#pragma once
#include <string>

namespace winhowdy::paths {

// ProgramData directory shared between UI and SYSTEM Credential Provider
std::wstring DataDir();
std::wstring ConfigPath();
std::wstring ProfilesPath();
std::wstring VaultPath();
std::wstring LogPath();

// Install / module directories (resolves models next to DLL/EXE first, then Program Files)
std::wstring ModuleDir();
std::wstring ModelsDir();
std::wstring YuNetModelPath();
std::wstring SFaceModelPath();

// Ensures DataDir exists; returns true on success
bool EnsureDataDir();

// Returns true if WinHowdyCP.dll is registered as a Windows Credential Provider
bool IsCredentialProviderInstalled();

// Helpers for UTF-8 <-> UTF-16 conversion
std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);

} // namespace winhowdy::paths
