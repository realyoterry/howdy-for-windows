#pragma once
// Per-user enrollment records: face templates + stored Windows password, each DPAPI-protected
// (CRYPTPROTECT_LOCAL_MACHINE + install-specific entropy) inside files in a SYSTEM/Admin-only directory.
#include <mutex>
#include <string>
#include <vector>

#include "../common/secure.h"

namespace howdy {

struct UserRecord {
  std::wstring domain, user;
  std::vector<std::vector<float>> templates;
  bool stale = false;  // stored password was rejected by Windows once; face unlock paused for this user
  uint64_t enrolledAt = 0;
  std::vector<uint8_t> pwBlob;  // DPAPI blob; never decrypted until a match succeeds
};

class Store {
 public:
  bool init(std::string& err);
  std::vector<UserRecord> loadAll();
  // password == nullptr keeps the existing one; templates == nullptr keeps existing templates.
  // Supplying a password clears the stale flag.
  bool save(const std::wstring& domain, const std::wstring& user, const SecureWString* password,
            const std::vector<std::vector<float>>* templates, std::string& err);
  bool setStale(const std::wstring& domain, const std::wstring& user, bool stale);
  bool remove(const std::wstring& domain, const std::wstring& user);
  bool getPassword(const UserRecord& rec, SecureWString& out);

 private:
  std::wstring fileFor(const std::wstring& domain, const std::wstring& user) const;
  bool read(const std::wstring& path, UserRecord& rec);
  bool write(const UserRecord& rec);
  std::mutex mu_;
  std::wstring dir_;
  SecureBytes entropy_;
};

}  // namespace howdy
