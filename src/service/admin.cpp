#include "admin.h"

#include <algorithm>

#include "../common/log.h"
#include "../common/match.h"
#include "../common/pipe.h"
#include "../common/version.h"
#include "../common/win_util.h"

namespace howdy {

using proto::Type;

namespace {

void Reply(HANDLE h, Type t, const proto::Writer& w) { pipe::WriteMessage(h, t, w.buf); }
void ReplyOk(HANDLE h) { Reply(h, Type::Ok, proto::Writer{}); }
void ReplyError(HANDLE h, const std::wstring& msg) {
  proto::Writer w;
  w.wstr(msg);
  Reply(h, Type::Error, w);
}

bool SplitAccount(const std::wstring& acct, std::wstring& domain, std::wstring& user, std::wstring& err) {
  if (acct.empty() || acct.find(L'@') != std::wstring::npos) {
    err = L"Use the account name or DOMAIN\\name (not an e-mail address).";
    return false;
  }
  size_t p = acct.find(L'\\');
  domain = p == std::wstring::npos ? win::ComputerName() : acct.substr(0, p);
  user = p == std::wstring::npos ? acct : acct.substr(p + 1);
  if (domain == L"." || domain.empty()) domain = win::ComputerName();
  if (user.empty()) { err = L"Missing account name."; return false; }
  return true;
}

// Rejects wrong passwords up front so a typo can't later cause bad-password lockouts at the lock screen.
bool ValidateCredentials(const std::wstring& domain, const std::wstring& user, const SecureWString& pw) {
  HANDLE tok = nullptr;
  if (!LogonUserW(user.c_str(), domain.c_str(), pw.c_str(), LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &tok))
    return false;
  CloseHandle(tok);
  return true;
}

std::vector<float> ReadTemplate(proto::Reader& r) {
  uint32_t dim = r.u32();
  if (dim == 0 || dim > 1024) throw std::length_error("bad dim");
  std::vector<float> t(dim);
  for (auto& f : t) f = r.f32();
  l2normalize(t);
  return t;
}

}  // namespace

void HandleAdminRequest(HANDLE h, const proto::Message& msg, Store& store) {
  try {
    proto::Reader r(msg.payload.data(), msg.payload.size());
    switch (msg.type) {
      case Type::Ping: {
        proto::Writer w;
        w.wstr(std::wstring(HOWDY_VERSION_W));
        Reply(h, Type::Pong, w);
        return;
      }
      case Type::EnrollSubmit:
      case Type::UpdatePassword: {
        std::wstring acct = r.wstr(), domain, user, why;
        SecureWString pw = r.wstr<SecureWString>(256);
        std::vector<std::vector<float>> tpl;
        if (msg.type == Type::EnrollSubmit) {
          uint32_t n = r.u32();
          if (n == 0 || n > 16) { ReplyError(h, L"Need between 1 and 16 face samples."); return; }
          for (uint32_t i = 0; i < n; ++i) tpl.push_back(ReadTemplate(r));
        }
        if (!SplitAccount(acct, domain, user, why)) { ReplyError(h, why); return; }
        if (!ValidateCredentials(domain, user, pw)) {
          HLOG_WARN("admin: credential validation failed for %ls\\%ls", domain.c_str(), user.c_str());
          ReplyError(h, L"Windows rejected that account name / password.");
          return;
        }
        std::string err;
        bool ok = store.save(domain, user, &pw, msg.type == Type::EnrollSubmit ? &tpl : nullptr, err);
        if (!ok) { ReplyError(h, win::Widen(err)); return; }
        HLOG_INFO("admin: %s for %ls\\%ls", msg.type == Type::EnrollSubmit ? "enrolled" : "password updated", domain.c_str(), user.c_str());
        ReplyOk(h);
        return;
      }
      case Type::MatchProbe: {
        std::vector<float> probe = ReadTemplate(r);
        float best = -1.f;
        std::wstring who;
        for (auto& rec : store.loadAll())
          for (auto& t : rec.templates) {
            float s = cosine(probe, t);
            if (s > best) { best = s; who = rec.domain + L"\\" + rec.user; }
          }
        proto::Writer w;
        w.f32(best);
        w.wstr(who);
        Reply(h, Type::MatchResult, w);
        return;
      }
      case Type::RemoveUser: {
        std::wstring domain, user, why;
        if (!SplitAccount(r.wstr(), domain, user, why)) { ReplyError(h, why); return; }
        if (store.remove(domain, user)) ReplyOk(h);
        else ReplyError(h, L"That account is not enrolled.");
        return;
      }
      case Type::ListUsers: {
        auto recs = store.loadAll();
        proto::Writer w;
        w.u32(uint32_t(recs.size()));
        for (auto& rec : recs) {
          w.wstr(rec.domain + L"\\" + rec.user);
          w.u32(uint32_t(rec.templates.size()));
          w.u8(rec.stale ? 1 : 0);
        }
        Reply(h, Type::UserList, w);
        return;
      }
      default:
        ReplyError(h, L"Unknown request.");
    }
  } catch (const std::exception& e) {
    HLOG_WARN("admin: malformed request (%s)", e.what());
    ReplyError(h, L"Malformed request.");
  }
}

}  // namespace howdy
