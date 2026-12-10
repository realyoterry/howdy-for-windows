#pragma once
#include <windows.h>

#include <functional>
#include <mutex>

#include "../common/protocol.h"
#include "model_host.h"
#include "store.h"

namespace howdy {

struct AuthContext {
  DWORD sessionId = 0;
  int scenario = 2;  // 1 logon, 2 unlock
};

struct AuthResult {
  proto::Status status = proto::Status::InternalError;
  std::wstring domain, user;
  SecureWString password;
};

class Authenticator {
 public:
  Authenticator(ModelHost& host, Store& store) : host_(host), store_(store) {}
  // Blocks until success, failure or timeout. Runs only while the session is locked / at sign-in.
  AuthResult run(const AuthContext& ctx, const std::function<void(proto::Status)>& notify,
                 const std::function<bool()>& cancelled);

 private:
  ModelHost& host_;
  Store& store_;
  std::mutex mu_;
  int failures_ = 0;
  ULONGLONG lockoutUntil_ = 0;
};

}  // namespace howdy
