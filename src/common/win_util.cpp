#include "win_util.h"

#include <aclapi.h>
#include <bcrypt.h>
#include <sddl.h>
#include <shlobj.h>
#include <wincrypt.h>
#include <dpapi.h>  // CryptProtectData / CryptUnprotectData (crypt32.lib)

#include <iterator>

namespace howdy::win {

std::wstring Widen(const std::string& s) {
  if (s.empty()) return L"";
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}

std::string Narrow(const std::wstring& w) {
  if (w.empty()) return "";
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(size_t(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

std::filesystem::path DataDir() {
  PWSTR p = nullptr;
  std::filesystem::path out = L"C:\\ProgramData";
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &p)) && p) out = p;
  CoTaskMemFree(p);
  return out / L"HowdyForWindows";
}

std::filesystem::path ExeDir() {
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&ExeDir), &self);
  wchar_t buf[MAX_PATH * 2] = {0};
  GetModuleFileNameW(self, buf, DWORD(std::size(buf)));
  return std::filesystem::path(buf).parent_path();
}

std::filesystem::path ConfigPath() { return DataDir() / L"config.ini"; }

bool CreateSecuredDirectory(const std::filesystem::path& p, const wchar_t* sddl) {
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, nullptr)) return false;
  SECURITY_ATTRIBUTES sa{sizeof sa, sd, FALSE};
  CreateDirectoryW(p.c_str(), &sa);  // may already exist; DACL is (re)applied below either way
  BOOL present = FALSE, defaulted = FALSE;
  PACL dacl = nullptr;
  bool ok = false;
  if (GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present) {
    std::wstring path = p.wstring();
    ok = SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT,
                               DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr,
                               dacl, nullptr) == ERROR_SUCCESS;
  }
  LocalFree(sd);
  return ok;
}

bool IsElevated() {
  HANDLE tok = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
  TOKEN_ELEVATION e{};
  DWORD n = 0;
  bool r = GetTokenInformation(tok, TokenElevation, &e, sizeof e, &n) && e.TokenIsElevated;
  CloseHandle(tok);
  return r;
}

bool ProcessIsSystem(DWORD pid) {
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!proc) return false;
  HANDLE tok = nullptr;
  bool result = false;
  if (OpenProcessToken(proc, TOKEN_QUERY, &tok)) {
    BYTE buf[256];
    DWORD n = 0;
    if (GetTokenInformation(tok, TokenUser, buf, sizeof buf, &n)) {
      BYTE sidBuf[SECURITY_MAX_SID_SIZE];
      DWORD sz = sizeof sidBuf;
      if (CreateWellKnownSid(WinLocalSystemSid, nullptr, sidBuf, &sz))
        result = EqualSid(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, sidBuf) != FALSE;
    }
    CloseHandle(tok);
  }
  CloseHandle(proc);
  return result;
}

std::wstring ProcessImagePath(DWORD pid) {
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!proc) return L"";
  wchar_t buf[MAX_PATH * 2];
  DWORD n = DWORD(std::size(buf));
  std::wstring out;
  if (QueryFullProcessImageNameW(proc, 0, buf, &n)) out.assign(buf, n);
  CloseHandle(proc);
  return out;
}

bool PathEqualsNoCase(const std::wstring& a, const std::wstring& b) {
  return CompareStringOrdinal(a.c_str(), int(a.size()), b.c_str(), int(b.size()), TRUE) == CSTR_EQUAL;
}

bool RandomBytes(void* p, size_t n) {
  return BCryptGenRandom(nullptr, static_cast<PUCHAR>(p), ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0;
}

std::wstring ComputerName() {
  wchar_t buf[MAX_COMPUTERNAME_LENGTH + 1];
  DWORD n = DWORD(std::size(buf));
  return GetComputerNameW(buf, &n) ? std::wstring(buf, n) : L".";
}

}  // namespace howdy::win

namespace howdy::dpapi {

bool Protect(const SecureBytes& plain, const SecureBytes& entropy, std::vector<uint8_t>& out) {
  DATA_BLOB in{DWORD(plain.size()), const_cast<BYTE*>(plain.data())};
  DATA_BLOB ent{DWORD(entropy.size()), const_cast<BYTE*>(entropy.data())};
  DATA_BLOB res{};
  if (!CryptProtectData(&in, L"HowdyForWindows", &ent, nullptr, nullptr,
                        CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &res))
    return false;
  out.assign(res.pbData, res.pbData + res.cbData);
  LocalFree(res.pbData);
  return true;
}

bool Unprotect(const std::vector<uint8_t>& blob, const SecureBytes& entropy, SecureBytes& out) {
  DATA_BLOB in{DWORD(blob.size()), const_cast<BYTE*>(blob.data())};
  DATA_BLOB ent{DWORD(entropy.size()), const_cast<BYTE*>(entropy.data())};
  DATA_BLOB res{};
  if (!CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &res)) return false;
  out.assign(res.pbData, res.pbData + res.cbData);
  SecureZeroMemory(res.pbData, res.cbData);  // wipe the OS-allocated copy before freeing it
  LocalFree(res.pbData);
  return true;
}

}  // namespace howdy::dpapi
