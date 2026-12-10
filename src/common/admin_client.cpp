#include "admin_client.h"

#include <windows.h>

#include <cmath>
#include <stdexcept>

#include "pipe.h"
#include "protocol.h"

namespace howdy::admin {

using proto::Type;

namespace {

bool Call(Type t, Type expected, const proto::Writer& w, proto::Message& resp, std::wstring& err) {
  // requireSystemServer: never hand a password to a process that merely squatted the pipe name.
  HANDLE h = pipe::Connect(proto::kAdminPipeName, 2000, /*requireSystemServer=*/true);
  if (h == INVALID_HANDLE_VALUE) {
    err = L"Can't reach the Howdy service. Is it running, and is this window elevated?";
    return false;
  }
  bool ok = pipe::WriteMessage(h, t, w.buf, 5000) && pipe::ReadMessage(h, resp, 20000);
  if (ok) ok = pipe::Acknowledge(h, 1000);
  CloseHandle(h);
  if (!ok) { err = L"The service did not answer."; return false; }
  if (resp.type == Type::Error) {
    try {
      proto::Reader r(resp.payload.data(), resp.payload.size());
      err = r.wstr(1024);
    } catch (...) { err = L"Request failed."; }
    return false;
  }
  if (resp.type != expected) {
    err = L"The service returned an unexpected response.";
    return false;
  }
  return true;
}

bool CallOk(Type t, const proto::Writer& w, std::wstring& err) {
  proto::Message m;
  if (!Call(t, Type::Ok, w, m, err)) return false;
  if (!m.payload.empty()) {
    err = L"The service returned an invalid success response.";
    return false;
  }
  return true;
}

}  // namespace

bool Ping(std::wstring& version, std::wstring& err) {
  proto::Message m;
  if (!Call(Type::Ping, Type::Pong, proto::Writer{}, m, err)) return false;
  try {
    proto::Reader r(m.payload.data(), m.payload.size());
    version = r.wstr();
    if (version.empty() || r.remaining() != 0) throw std::runtime_error("invalid version response");
  }
  catch (...) { err = L"The service returned an invalid version response."; return false; }
  return true;
}

bool Enroll(const std::wstring& account, const SecureWString& password, const std::vector<std::vector<float>>& samples, std::wstring& err) {
  try {
    proto::Writer w;
    w.wstr(account);
    w.wstr(password);
    w.u32(uint32_t(samples.size()));
    for (const auto& s : samples) {
      w.u32(uint32_t(s.size()));
      for (float f : s) w.f32(f);
    }
    return CallOk(Type::EnrollSubmit, w, err);
  } catch (const std::exception&) {
    err = L"Could not build the request.";
    return false;
  }
}

bool UpdatePassword(const std::wstring& account, const SecureWString& password, std::wstring& err) {
  try {
    proto::Writer w;
    w.wstr(account);
    w.wstr(password);
    return CallOk(Type::UpdatePassword, w, err);
  } catch (const std::exception&) {
    err = L"Could not build the request.";
    return false;
  }
}

bool Probe(const std::vector<float>& e, float& score, std::wstring& who, std::wstring& err) {
  proto::Writer w;
  w.u32(uint32_t(e.size()));
  for (float f : e) w.f32(f);
  proto::Message m;
  if (!Call(Type::MatchProbe, Type::MatchResult, w, m, err)) return false;
  try {
    proto::Reader r(m.payload.data(), m.payload.size());
    score = r.f32();
    who = r.wstr();
    if (!std::isfinite(score) || r.remaining() != 0) throw std::runtime_error("invalid match response");
  } catch (...) { err = L"The service returned an invalid match response."; return false; }
  return true;
}

bool Remove(const std::wstring& account, std::wstring& err) {
  proto::Writer w;
  w.wstr(account);
  return CallOk(Type::RemoveUser, w, err);
}

bool List(std::vector<UserInfo>& out, std::wstring& err) {
  proto::Message m;
  if (!Call(Type::ListUsers, Type::UserList, proto::Writer{}, m, err)) return false;
  out.clear();
  try {
    proto::Reader r(m.payload.data(), m.payload.size());
    uint32_t n = r.u32();
    if (n > 256) {
      err = L"The service returned too many enrolled accounts.";
      return false;
    }
    for (uint32_t i = 0; i < n; ++i) {
      UserInfo u;
      u.name = r.wstr();
      u.templates = r.u32();
      u.stale = r.u8() != 0;
      out.push_back(std::move(u));
    }
    if (r.remaining() != 0) {
      out.clear();
      err = L"The service returned an invalid account list.";
      return false;
    }
  } catch (...) { out.clear(); err = L"The service returned an invalid account list."; return false; }
  return true;
}

}  // namespace howdy::admin
