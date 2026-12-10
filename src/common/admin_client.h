#pragma once
// Client for the service's admin pipe (used by the settings app / CLI; requires elevation).
#include <string>
#include <vector>

#include "secure.h"

namespace howdy::admin {

struct UserInfo {
  std::wstring name;
  uint32_t templates = 0;
  bool stale = false;
};

bool Ping(std::wstring& version, std::wstring& err);
bool Enroll(const std::wstring& account, const SecureWString& password, const std::vector<std::vector<float>>& samples, std::wstring& err);
bool UpdatePassword(const std::wstring& account, const SecureWString& password, std::wstring& err);
bool Probe(const std::vector<float>& embedding, float& score, std::wstring& who, std::wstring& err);
bool Remove(const std::wstring& account, std::wstring& err);
bool List(std::vector<UserInfo>& out, std::wstring& err);

}  // namespace howdy::admin
