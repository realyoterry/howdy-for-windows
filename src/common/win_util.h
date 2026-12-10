#pragma once
// Windows helpers: paths, ACL-protected directories, process identity checks, DPAPI.
#ifndef _WIN32
#error "Windows only"
#endif
#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

#include "secure.h"

namespace howdy::win {

std::wstring Widen(const std::string& utf8);
std::string Narrow(const std::wstring& wide);

std::filesystem::path DataDir();    // %ProgramData%\HowdyForWindows
std::filesystem::path ExeDir();     // directory of the running module
std::filesystem::path ConfigPath(); // DataDir()\config.ini

// SDDL for data directories: SYSTEM + Administrators only, inheritable, inheritance blocked.
constexpr const wchar_t* kDataDirSddl = L"D:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
constexpr const wchar_t* kSecretFileSddl = L"D:PAI(A;;FA;;;SY)";

bool CreateSecuredDirectory(const std::filesystem::path& p, const wchar_t* sddl);
bool IsElevated();
bool ProcessIsSystem(DWORD pid);
std::wstring ProcessImagePath(DWORD pid);
bool PathEqualsNoCase(const std::wstring& a, const std::wstring& b);
bool RandomBytes(void* p, size_t n);
std::wstring ComputerName();

}  // namespace howdy::win

namespace howdy::dpapi {
// CRYPTPROTECT_LOCAL_MACHINE + caller supplied entropy. See SECURITY.md for what this does and
// does not protect against.
bool Protect(const SecureBytes& plain, const SecureBytes& entropy, std::vector<uint8_t>& out);
bool Unprotect(const std::vector<uint8_t>& blob, const SecureBytes& entropy, SecureBytes& out);
}  // namespace howdy::dpapi
