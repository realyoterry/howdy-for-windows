#pragma once
// Wire protocol shared by the Credential Provider, the service and the settings app.
// Portable (no Windows headers) so it can be unit-tested on any platform.
//
// Frame:  u32 magic 'HWD1' | u16 version | u16 type | u32 payloadLen | payload...
// All integers little-endian. Strings: u32 charCount + UTF-16LE code units.
//
// Auth pipe (SYSTEM only, client must be LogonUI.exe):
//   AuthRequest        P->S  u32 scenario (1 = logon, 2 = unlock)  u32 reserved
//   AuthStatus         S->P  u32 Status
//   AuthSuccess        S->P  wstr domain, wstr user, wstr password
//   AuthFailure        S->P  u32 Status
//   CredentialRejected P->S  wstr domain, wstr user, u32 ntstatus
//   Acknowledgement   P->S  empty payload; confirms a response was read
// Admin pipe (SYSTEM + Administrators):
//   EnrollSubmit   wstr account, wstr password, u32 n, n x (u32 dim, dim x f32)
//   UpdatePassword wstr account, wstr password
//   MatchProbe     u32 dim, dim x f32          -> MatchResult f32 score, wstr user
//   RemoveUser     wstr account                -> Ok
//   ListUsers                                  -> UserList u32 n, n x (wstr user, u32 templates, u8 stale)
//   Ping                                       -> Pong wstr version
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "secure.h"

namespace howdy::proto {

constexpr uint32_t kMagic = 0x31445748u;  // "HWD1"
constexpr uint16_t kVersion = 1;
constexpr size_t kHeaderSize = 12;
constexpr uint32_t kMaxPayload = 64 * 1024;

constexpr const wchar_t* kAuthPipeName = L"\\\\.\\pipe\\HowdyForWindows.Auth";
constexpr const wchar_t* kAdminPipeName = L"\\\\.\\pipe\\HowdyForWindows.Admin";
constexpr const wchar_t* kAuthPipeSddl = L"D:P(A;;GA;;;SY)";                // SYSTEM only
constexpr const wchar_t* kAdminPipeSddl = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";   // SYSTEM + Administrators

enum class Type : uint16_t {
  AuthRequest = 1,
  AuthStatus = 2,
  AuthSuccess = 3,
  AuthFailure = 4,
  CredentialRejected = 5,
  Acknowledgement = 6,
  EnrollSubmit = 100,
  MatchProbe = 101,
  RemoveUser = 102,
  ListUsers = 103,
  UpdatePassword = 104,
  Ping = 105,
  Ok = 200,
  Error = 201,
  MatchResult = 202,
  UserList = 203,
  Pong = 204,
};

enum class Status : uint32_t {
  Searching = 1,
  NoFace = 2,
  LowLight = 3,
  TooFar = 4,
  SpoofSuspected = 5,
  NotRecognized = 6,
  CameraUnavailable = 7,
  Success = 8,
  TimedOut = 9,
  Disabled = 10,
  NoEnrollment = 11,
  StoredPasswordInvalid = 12,
  Cancelled = 13,
  RateLimited = 14,
  Busy = 15,
  NotAllowed = 16,
  InternalError = 17,
};

inline const wchar_t* statusText(Status s) {
  switch (s) {
    case Status::Searching:
    case Status::NoFace: return L"Looking for you...";
    case Status::LowLight: return L"It's too dark, or the camera is covered.";
    case Status::TooFar: return L"Move a little closer.";
    case Status::SpoofSuspected: return L"Couldn't verify a live face.";
    case Status::NotRecognized: return L"Couldn't recognize you.";
    case Status::CameraUnavailable: return L"Camera unavailable.";
    case Status::Success: return L"Hello!";
    case Status::TimedOut: return L"Didn't see you in time.";
    case Status::Disabled: return L"Face unlock is turned off.";
    case Status::NoEnrollment: return L"No face enrolled for this account.";
    case Status::StoredPasswordInvalid: return L"Saved password is out of date. Update it in Howdy.";
    case Status::Cancelled: return L"Cancelled.";
    case Status::RateLimited: return L"Too many attempts. Please wait a moment.";
    case Status::Busy: return L"Camera is busy.";
    case Status::NotAllowed: return L"Face unlock isn't available right now.";
    case Status::InternalError: return L"Face unlock hit a problem.";
  }
  return L"";
}

class Writer {
 public:
  void u8(uint8_t v) { buf.push_back(v); }
  void u16(uint16_t v) { for (int i = 0; i < 2; ++i) buf.push_back(uint8_t(v >> (8 * i))); }
  void u32(uint32_t v) { for (int i = 0; i < 4; ++i) buf.push_back(uint8_t(v >> (8 * i))); }
  void u64(uint64_t v) { for (int i = 0; i < 8; ++i) buf.push_back(uint8_t(v >> (8 * i))); }
  void f32(float f) { uint32_t v; std::memcpy(&v, &f, 4); u32(v); }
  template <class S>
  void wstr(const S& s) {
    size_t n = s.size();
    if (n > 4096) throw std::length_error("string too long");
    u32(uint32_t(n));
    const wchar_t* p = s.c_str();
    for (size_t i = 0; i < n; ++i) u16(uint16_t(p[i]));
  }
  void bytes(const uint8_t* p, size_t n) {
    if (n && !p) throw std::invalid_argument("null byte source");
    if (n) buf.insert(buf.end(), p, p + n);
  }
  SecureBytes buf;
};

class Reader {
 public:
  Reader(const uint8_t* p, size_t n) : p_(p), n_(n) {
    if (n && !p) throw std::invalid_argument("null message buffer");
  }
  uint8_t u8() { need(1); return p_[o_++]; }
  uint16_t u16() { need(2); uint16_t v = uint16_t(p_[o_] | (p_[o_ + 1] << 8)); o_ += 2; return v; }
  uint32_t u32() {
    need(4);
    uint32_t v = uint32_t(p_[o_]) | (uint32_t(p_[o_ + 1]) << 8) | (uint32_t(p_[o_ + 2]) << 16) | (uint32_t(p_[o_ + 3]) << 24);
    o_ += 4;
    return v;
  }
  uint64_t u64() { uint64_t lo = u32(); uint64_t hi = u32(); return lo | (hi << 32); }
  float f32() { uint32_t v = u32(); float f; std::memcpy(&f, &v, 4); return f; }
  template <class S = std::wstring>
  S wstr(uint32_t maxChars = 512) {
    uint32_t n = u32();
    if (n > maxChars) throw std::length_error("string too long");
    need(size_t(n) * 2);
    std::vector<wchar_t, ZeroAllocator<wchar_t>> tmp(n);
    for (uint32_t i = 0; i < n; ++i) tmp[i] = wchar_t(u16());
    S s;
    if (n) s.assign(tmp.data(), n);
    return s;
  }
  void bytes(std::vector<uint8_t>& out, size_t n) {
    need(n);
    if (!n) { out.clear(); return; }
    out.assign(p_ + o_, p_ + o_ + n);
    o_ += n;
  }
  size_t remaining() const { return n_ - o_; }

 private:
  void need(size_t k) const {
    if (n_ - o_ < k) throw std::out_of_range("truncated message");
  }
  const uint8_t* p_;
  size_t n_;
  size_t o_ = 0;
};

struct Message {
  Type type{};
  SecureBytes payload;
};

inline SecureBytes encode(Type t, const SecureBytes& payload) {
  if (payload.size() > kMaxPayload) throw std::length_error("payload too large");
  Writer w;
  w.u32(kMagic);
  w.u16(kVersion);
  w.u16(uint16_t(t));
  w.u32(uint32_t(payload.size()));
  w.bytes(payload.data(), payload.size());
  return std::move(w.buf);
}

inline bool validType(uint16_t t) {
  return (t >= uint16_t(Type::AuthRequest) && t <= uint16_t(Type::Acknowledgement)) ||
         (t >= uint16_t(Type::EnrollSubmit) && t <= uint16_t(Type::Ping)) ||
         (t >= uint16_t(Type::Ok) && t <= uint16_t(Type::Pong));
}

// Validates a 12-byte header. Returns false for bad magic / version / oversize payload.
inline bool parseHeader(const uint8_t* h, Type& type, uint32_t& len) {
  if (!h) return false;
  Reader r(h, kHeaderSize);
  if (r.u32() != kMagic) return false;
  if (r.u16() != kVersion) return false;
  uint16_t rawType = r.u16();
  if (!validType(rawType)) return false;
  type = Type(rawType);
  len = r.u32();
  return len <= kMaxPayload;
}

}  // namespace howdy::proto
