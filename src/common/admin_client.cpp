#include "admin_client.h"

#include <windows.h>

#include "pipe.h"
#include "protocol.h"

namespace howdy::admin {

using proto::Type;

namespace {

bool Call(Type t, const proto::Writer& w, proto::Message& resp, std::wstring& err) {
  // requireSystemServer: never hand a password to a process that merely squatted the pipe name.
  HANDLE h = pipe::Connect(proto::kAdminPipeName, 2000, /*requireSystemServer=*/true);
  if (h == INVALID_HANDLE_VALUE) {
    err = L"Can't reach the Howdy service. Is it running, and is this window elevated?";
    return false;
  }
  bool ok = pipe::WriteMessage(h, t, w.buf, 5000) && pipe::ReadMessage(h, resp, 20000);
  CloseHandle(h);
  if (!ok) { err = L"The service did not answer."; return false; }
  if (resp.type == Type::Error) {
    try {
      proto::Reader r(resp.payload.data(), resp.payload.size());
      err = r.wstr(1024);
    } catch (...) { err = L"Request failed."; }
    return false;
  }
  return true;
}

bool CallOk(Type t, const proto::Writer& w, std::wstring& err) {
  proto::Message m;
  return Call(t, w, m, err);
}

}  // namespace

bool Ping(std::wstring& version, std::wstring& err) {
  proto::Message m;
  if (!Call(Type::Ping, proto::Writer{}, m, err)) return false;
  try { proto::Reader r(m.payload.data(), m.payload.size()); version = r.wstr(); } catch (...) { return false; }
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
  if (!Call(Type::MatchProbe, w, m, err)) return false;
  try {
    proto::Reader r(m.payload.data(), m.payload.size());
    score = r.f32();
    who = r.wstr();
  } catch (...) { return false; }
  return true;
}

bool Remove(const std::wstring& account, std::wstring& err) {
  proto::Writer w;
  w.wstr(account);
  return CallOk(Type::RemoveUser, w, err);
}

bool List(std::vector<UserInfo>& out, std::wstring& err) {
  proto::Message m;
  if (!Call(Type::ListUsers, proto::Writer{}, m, err)) return false;
  try {
    proto::Reader r(m.payload.data(), m.payload.size());
    uint32_t n = r.u32();
    out.clear();
    for (uint32_t i = 0; i < n && i < 256; ++i) {
      UserInfo u;
      u.name = r.wstr();
      u.templates = r.u32();
      u.stale = r.u8() != 0;
      out.push_back(std::move(u));
    }
  } catch (...) { return false; }
  return true;
}

}  // namespace howdy::admin
