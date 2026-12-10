#include "store.h"

#include <windows.h>
#include <sddl.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "../common/log.h"
#include "../common/protocol.h"
#include "../common/win_util.h"

namespace howdy {

namespace {
constexpr uint32_t kRecMagic = 0x31525748u;  // "HWR1"
constexpr size_t kMaxTemplates = 16, kMaxDim = 1024;

bool ReadWholeFile(const std::wstring& path, SecureBytes& out) {
  std::ifstream f(std::filesystem::path(path), std::ios::binary | std::ios::ate);
  if (!f) return false;
  std::streamoff n = f.tellg();
  if (n <= 0 || n > (1 << 20)) return false;
  out.resize(size_t(n));
  f.seekg(0);
  f.read(reinterpret_cast<char*>(out.data()), n);
  return bool(f);
}

std::wstring HexName(const std::wstring& s) {
  static const wchar_t* d = L"0123456789abcdef";
  std::wstring out;
  for (wchar_t c : s) {
    for (int sh = 12; sh >= 0; sh -= 4) out.push_back(d[(c >> sh) & 0xF]);
  }
  return out;
}

std::wstring Lower(std::wstring s) {
  CharLowerBuffW(s.data(), DWORD(s.size()));
  return s;
}
}  // namespace

bool Store::init(std::string& err) {
  std::lock_guard<std::mutex> lk(mu_);
  auto root = win::DataDir();
  if (!win::CreateSecuredDirectory(root, win::kDataDirSddl)) { err = "cannot secure data directory"; return false; }
  auto users = root / L"users";
  if (!win::CreateSecuredDirectory(users, win::kDataDirSddl)) { err = "cannot secure users directory"; return false; }
  dir_ = users.wstring();

  // Install-specific entropy: SYSTEM-only file, created once.
  auto ent = root / L"entropy.bin";
  SecureBytes raw;
  auto readEntropy = [&] { return ReadWholeFile(ent.wstring(), raw) && raw.size() == 32; };
  DWORD attr = GetFileAttributesW(ent.c_str());
  if (attr != INVALID_FILE_ATTRIBUTES) {
    if (!readEntropy()) {
      err = "existing entropy file is unreadable or corrupt; refusing to replace it";
      return false;
    }
  } else {
    DWORD attrError = GetLastError();
    if (attrError != ERROR_FILE_NOT_FOUND && attrError != ERROR_PATH_NOT_FOUND) {
      err = "cannot inspect entropy file";
      return false;
    }
    raw.assign(32, 0);
    if (!win::RandomBytes(raw.data(), raw.size())) { err = "RNG failed"; return false; }
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(win::kSecretFileSddl, SDDL_REVISION_1, &sd, nullptr)) {
      err = "bad SDDL";
      return false;
    }
    SECURITY_ATTRIBUTES sa{sizeof sa, sd, FALSE};
    HANDLE h = CreateFileW(ent.c_str(), GENERIC_WRITE, 0, &sa, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    LocalFree(sd);
    if (h == INVALID_HANDLE_VALUE) {
      DWORD createError = GetLastError();
      if ((createError == ERROR_FILE_EXISTS || createError == ERROR_ALREADY_EXISTS) && readEntropy()) {
        // Another service start created the entropy file first.
      } else {
        err = "cannot create a valid entropy file";
        return false;
      }
    } else {
      DWORD w = 0;
      bool ok = WriteFile(h, raw.data(), DWORD(raw.size()), &w, nullptr) && w == DWORD(raw.size()) && FlushFileBuffers(h);
      CloseHandle(h);
      if (!ok) {
        DeleteFileW(ent.c_str());
        err = "cannot write entropy file";
        return false;
      }
    }
  }
  const char* tag = "HowdyForWindows.v1";
  entropy_.assign(raw.begin(), raw.end());
  entropy_.insert(entropy_.end(), tag, tag + strlen(tag));
  return true;
}

std::wstring Store::fileFor(const std::wstring& domain, const std::wstring& user) const {
  return dir_ + L"\\" + HexName(Lower(domain + L"\\" + user)) + L".rec";
}

bool Store::read(const std::wstring& path, UserRecord& rec) {
  SecureBytes raw;
  if (!ReadWholeFile(path, raw)) return false;
  try {
    proto::Reader r(raw.data(), raw.size());
    if (r.u32() != kRecMagic || r.u32() != 1) return false;
    rec.domain = r.wstr();
    rec.user = r.wstr();
    rec.stale = r.u8() != 0;
    rec.enrolledAt = r.u64();
    std::vector<uint8_t> tplBlob;
    r.bytes(tplBlob, r.u32());
    r.bytes(rec.pwBlob, r.u32());
    SecureBytes tpl;
    if (!dpapi::Unprotect(tplBlob, entropy_, tpl)) return false;
    proto::Reader tr(tpl.data(), tpl.size());
    uint32_t n = tr.u32();
    if (n > kMaxTemplates) return false;
    rec.templates.clear();
    for (uint32_t i = 0; i < n; ++i) {
      uint32_t dim = tr.u32();
      if (dim == 0 || dim > kMaxDim) return false;
      std::vector<float> t(dim);
      for (auto& f : t) f = tr.f32();
      rec.templates.push_back(std::move(t));
    }
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

bool Store::write(const UserRecord& rec) {
  try {
    proto::Writer tpl;
    tpl.u32(uint32_t(rec.templates.size()));
    for (const auto& t : rec.templates) {
      tpl.u32(uint32_t(t.size()));
      for (float f : t) tpl.f32(f);
    }
    std::vector<uint8_t> tplBlob;
    if (!dpapi::Protect(tpl.buf, entropy_, tplBlob)) return false;
    proto::Writer w;
    w.u32(kRecMagic);
    w.u32(1);
    w.wstr(rec.domain);
    w.wstr(rec.user);
    w.u8(rec.stale ? 1 : 0);
    w.u64(rec.enrolledAt);
    w.u32(uint32_t(tplBlob.size()));
    w.bytes(tplBlob.data(), tplBlob.size());
    w.u32(uint32_t(rec.pwBlob.size()));
    w.bytes(rec.pwBlob.data(), rec.pwBlob.size());
    std::wstring path = fileFor(rec.domain, rec.user), tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = WriteFile(h, w.buf.data(), DWORD(w.buf.size()), &n, nullptr) && n == w.buf.size() && FlushFileBuffers(h);
    CloseHandle(h);
    return ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
  } catch (const std::exception&) {
    return false;
  }
}

std::vector<UserRecord> Store::loadAll() {
  std::lock_guard<std::mutex> lk(mu_);
  std::vector<UserRecord> out;
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((dir_ + L"\\*.rec").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return out;
  do {
    UserRecord rec;
    if (read(dir_ + L"\\" + fd.cFileName, rec)) out.push_back(std::move(rec));
    else HLOG_WARN("store: skipping unreadable record");
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  return out;
}

bool Store::save(const std::wstring& domain, const std::wstring& user, const SecureWString* password,
                 const std::vector<std::vector<float>>* templates, std::string& err) {
  std::lock_guard<std::mutex> lk(mu_);
  UserRecord rec;
  bool exists = read(fileFor(domain, user), rec);
  if (!exists && (!password || !templates)) { err = "account is not enrolled yet"; return false; }
  rec.domain = domain;
  rec.user = user;
  if (!exists) rec.enrolledAt = uint64_t(GetTickCount64());
  if (templates) {
    if (templates->empty() || templates->size() > kMaxTemplates) { err = "need 1-16 face samples"; return false; }
    for (auto& t : *templates) if (t.empty() || t.size() > kMaxDim) { err = "bad template size"; return false; }
    rec.templates = *templates;
  }
  if (password) {
    SecureBytes plain(reinterpret_cast<const uint8_t*>(password->c_str()),
                      reinterpret_cast<const uint8_t*>(password->c_str()) + password->size() * sizeof(wchar_t));
    bool ok = dpapi::Protect(plain, entropy_, rec.pwBlob);
    if (!ok) { err = "DPAPI failed"; return false; }
    rec.stale = false;
  }
  if (!write(rec)) { err = "cannot write record"; return false; }
  return true;
}

bool Store::setStale(const std::wstring& domain, const std::wstring& user, bool stale) {
  std::lock_guard<std::mutex> lk(mu_);
  UserRecord rec;
  if (!read(fileFor(domain, user), rec)) return false;
  rec.stale = stale;
  return write(rec);
}

bool Store::remove(const std::wstring& domain, const std::wstring& user) {
  std::lock_guard<std::mutex> lk(mu_);
  return DeleteFileW(fileFor(domain, user).c_str()) != 0;
}

bool Store::getPassword(const UserRecord& rec, SecureWString& out) {
  SecureBytes plain;
  if (!dpapi::Unprotect(rec.pwBlob, entropy_, plain) || plain.size() % sizeof(wchar_t) != 0) return false;
  out.assign(reinterpret_cast<const wchar_t*>(plain.data()), plain.size() / sizeof(wchar_t));
  return true;  // `plain` is zeroed by its allocator on destruction
}

}  // namespace howdy
