#include "credential.h"

#include <ntsecapi.h>
#include <process.h>
#include <shlwapi.h>

#include <vector>

#include "../common/log.h"
#include "../common/pipe.h"
#include "../common/protocol.h"
#include "guid.h"
#include "provider.h"

extern LONG g_dllRefs;

using namespace howdy;

namespace {

constexpr UINT WM_HOWDY_STATUS = WM_APP + 1;
constexpr UINT WM_HOWDY_FAIL = WM_APP + 2;
constexpr UINT WM_HOWDY_SUCCESS = WM_APP + 3;
constexpr wchar_t kWndClass[] = L"HowdyForWindowsMsgWnd";
constexpr LONG kStatusWrongPassword = LONG(0xC000006A);

// ------------------------------------------------------------------------------------------
// Worker thread: talks to the service, posts results to the credential's message window.
// ------------------------------------------------------------------------------------------
void Post(const std::shared_ptr<AuthShared>& s, UINT msg, WPARAM wp) {
  PostMessageW(s->hwnd, msg, wp, LPARAM(s->generation));
}

unsigned __stdcall Worker(void* arg) {
  std::unique_ptr<std::shared_ptr<AuthShared>> holder(static_cast<std::shared_ptr<AuthShared>*>(arg));
  std::shared_ptr<AuthShared> s = *holder;
  HANDLE h = pipe::Connect(proto::kAuthPipeName, 1500, /*requireSystemServer=*/true);
  if (h == INVALID_HANDLE_VALUE) { Post(s, WM_HOWDY_FAIL, WPARAM(proto::Status::InternalError)); return 0; }
  try {
    proto::Writer w;
    w.u32(uint32_t(s->scenario));
    w.u32(0);
    if (!pipe::WriteMessage(h, proto::Type::AuthRequest, w.buf)) { Post(s, WM_HOWDY_FAIL, WPARAM(proto::Status::InternalError)); CloseHandle(h); return 0; }
    const ULONGLONG deadline = GetTickCount64() + 20000;
    for (;;) {
      ULONGLONG now = GetTickCount64();
      proto::Message m;
      if (now >= deadline || !pipe::ReadMessage(h, m, DWORD(deadline - now), s->stop)) {
        Post(s, WM_HOWDY_FAIL, WPARAM(WaitForSingleObject(s->stop, 0) == WAIT_OBJECT_0 ? proto::Status::Cancelled : proto::Status::TimedOut));
        break;
      }
      if (!pipe::Acknowledge(h)) {
        Post(s, WM_HOWDY_FAIL, WPARAM(proto::Status::InternalError));
        break;
      }
      proto::Reader r(m.payload.data(), m.payload.size());
      if (m.type == proto::Type::AuthStatus) {
        Post(s, WM_HOWDY_STATUS, WPARAM(r.u32()));
      } else if (m.type == proto::Type::AuthSuccess) {
        {
          std::lock_guard<std::mutex> lk(s->mu);
          s->domain = r.wstr();
          s->user = r.wstr();
          s->password = r.wstr<SecureWString>(256);
        }
        Post(s, WM_HOWDY_SUCCESS, 0);
        break;
      } else if (m.type == proto::Type::AuthFailure) {
        Post(s, WM_HOWDY_FAIL, WPARAM(r.u32()));
        break;
      }
    }
  } catch (...) {
    Post(s, WM_HOWDY_FAIL, WPARAM(proto::Status::InternalError));
  }
  CloseHandle(h);
  return 0;
}

// ------------------------------------------------------------------------------------------
// Tile image drawn with GDI (no resources needed).
// ------------------------------------------------------------------------------------------
HBITMAP MakeTileBitmap(int n) {
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = n;
  bi.bmiHeader.biHeight = -n;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 24;
  void* bits = nullptr;
  HDC dc = CreateCompatibleDC(nullptr);
  HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bmp) { DeleteDC(dc); return nullptr; }
  HGDIOBJ old = SelectObject(dc, bmp);
  HBRUSH bg = CreateSolidBrush(RGB(0x1B, 0x5E, 0xD6));
  RECT rc{0, 0, n, n};
  FillRect(dc, &rc, bg);
  DeleteObject(bg);
  HPEN pen = CreatePen(PS_SOLID, n / 20, RGB(255, 255, 255));
  HGDIOBJ oldPen = SelectObject(dc, pen);
  HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
  Ellipse(dc, n * 20 / 100, n * 16 / 100, n * 80 / 100, n * 84 / 100);
  int ey = n * 42 / 100, er = n * 3 / 100;
  HBRUSH white = CreateSolidBrush(RGB(255, 255, 255));
  HGDIOBJ oldWhite = SelectObject(dc, white);
  Ellipse(dc, n * 40 / 100 - er, ey - er, n * 40 / 100 + er, ey + er);
  Ellipse(dc, n * 60 / 100 - er, ey - er, n * 60 / 100 + er, ey + er);
  SelectObject(dc, oldWhite);
  POINT smile[] = {
      {n * 39 / 100, n * 55 / 100},
      {n * 43 / 100, n * 65 / 100},
      {n * 57 / 100, n * 65 / 100},
      {n * 61 / 100, n * 55 / 100},
  };
  PolyBezier(dc, smile, ARRAYSIZE(smile));
  SelectObject(dc, oldBrush);
  SelectObject(dc, oldPen);
  DeleteObject(white);
  DeleteObject(pen);
  SelectObject(dc, old);
  DeleteDC(dc);
  return bmp;
}

// ------------------------------------------------------------------------------------------
// KERB_INTERACTIVE_[UNLOCK_]LOGON packing (string pointers are offsets from the buffer start).
// ------------------------------------------------------------------------------------------
HRESULT PackLogon(const std::wstring& domain, const std::wstring& user, const SecureWString& pw,
                  CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, BYTE** out, DWORD* outSize) {
  const bool unlock = cpus == CPUS_UNLOCK_WORKSTATION;
  const size_t dB = domain.size() * sizeof(wchar_t), uB = user.size() * sizeof(wchar_t), pB = pw.size() * sizeof(wchar_t);
  if (dB > 0xFFFE || uB > 0xFFFE || pB > 0xFFFE) return E_INVALIDARG;
  const size_t hdr = unlock ? sizeof(KERB_INTERACTIVE_UNLOCK_LOGON) : sizeof(KERB_INTERACTIVE_LOGON);
  const size_t total = hdr + dB + uB + pB;
  BYTE* buf = static_cast<BYTE*>(CoTaskMemAlloc(total));
  if (!buf) return E_OUTOFMEMORY;
  ZeroMemory(buf, total);
  auto* k = reinterpret_cast<KERB_INTERACTIVE_LOGON*>(buf);  // first member of the unlock struct too
  k->MessageType = unlock ? KerbWorkstationUnlockLogon : KerbInteractiveLogon;
  BYTE* p = buf + hdr;
  auto put = [&](UNICODE_STRING& us, const wchar_t* s, size_t bytes) {
    us.Length = us.MaximumLength = USHORT(bytes);
    us.Buffer = reinterpret_cast<PWSTR>(ULONG_PTR(p - buf));
    memcpy(p, s, bytes);
    p += bytes;
  };
  put(k->LogonDomainName, domain.c_str(), dB);
  put(k->UserName, user.c_str(), uB);
  put(k->Password, pw.c_str(), pB);
  *out = buf;
  *outSize = DWORD(total);
  return S_OK;
}

HRESULT NegotiatePackage(ULONG* pkg) {
  HANDLE lsa = nullptr;
  if (LsaConnectUntrusted(&lsa) != 0) return E_FAIL;
  char name[] = "Negotiate";
  LSA_STRING ls;
  ls.Buffer = name;
  ls.Length = USHORT(sizeof(name) - 1);
  ls.MaximumLength = USHORT(sizeof(name));
  NTSTATUS st = LsaLookupAuthenticationPackage(lsa, &ls, pkg);
  LsaDeregisterLogonProcess(lsa);
  return st == 0 ? S_OK : E_FAIL;
}

void NotifyRejected(const std::wstring& domain, const std::wstring& user, uint32_t nt) {
  HANDLE h = pipe::Connect(proto::kAuthPipeName, 500, true);
  if (h == INVALID_HANDLE_VALUE) return;
  try {
    proto::Writer w;
    w.wstr(domain);
    w.wstr(user);
    w.u32(nt);
    pipe::WriteMessage(h, proto::Type::CredentialRejected, w.buf, 1000);
  } catch (...) {}
  CloseHandle(h);
}

bool RetryUseful(proto::Status s) {
  return s != proto::Status::NoEnrollment && s != proto::Status::Disabled && s != proto::Status::StoredPasswordInvalid &&
         s != proto::Status::NotAllowed;
}

}  // namespace

// ------------------------------------------------------------------------------------------

HowdyCredential::HowdyCredential(HowdyProvider* owner, CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus) : owner_(owner), cpus_(cpus) {
  InterlockedIncrement(&g_dllRefs);
}

HowdyCredential::~HowdyCredential() {
  StopAuth();
  if (hwnd_) DestroyWindow(hwnd_);
  if (events_) events_->Release();
  InterlockedDecrement(&g_dllRefs);
}

ULONG HowdyCredential::AddRef() { return InterlockedIncrement(&ref_); }
ULONG HowdyCredential::Release() {
  LONG r = InterlockedDecrement(&ref_);
  if (r == 0) delete this;
  return r;
}
HRESULT HowdyCredential::QueryInterface(REFIID riid, void** ppv) {
  static const QITAB qit[] = {QITABENT(HowdyCredential, ICredentialProviderCredential), {0}};
  return QISearch(this, qit, riid, ppv);
}

bool HowdyCredential::EnsureWindow() {
  if (hwnd_) return true;
  static bool registered = false;
  if (!registered) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kWndClass;
    RegisterClassW(&wc);  // ok if it already exists
    registered = true;
  }
  hwnd_ = CreateWindowExW(0, kWndClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), this);
  return hwnd_ != nullptr;
}

LRESULT CALLBACK HowdyCredential::WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCCREATE) {
    SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    return DefWindowProcW(h, msg, wp, lp);
  }
  auto* self = reinterpret_cast<HowdyCredential*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  if (self && msg >= WM_HOWDY_STATUS && msg <= WM_HOWDY_SUCCESS) {
    try { self->OnMessage(msg, wp, lp); } catch (...) {}
    return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

void HowdyCredential::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
  if (DWORD(lp) != generation_ || !running_) return;  // stale message from a previous scan
  switch (msg) {
    case WM_HOWDY_STATUS:
      SetStatus(proto::statusText(proto::Status(wp)));
      break;
    case WM_HOWDY_FAIL: {
      running_ = false;
      auto st = proto::Status(wp);
      std::wstring t = proto::statusText(st);
      SetStatus(t + L" Use your PIN or password.");
      ShowRetry(RetryUseful(st));
      HLOG_INFO("scan ended: status %u", unsigned(wp));
      break;
    }
    case WM_HOWDY_SUCCESS: {
      running_ = false;
      {
        std::lock_guard<std::mutex> lk(shared_->mu);
        domain_ = shared_->domain;
        user_ = shared_->user;
        password_ = shared_->password;
        shared_->password.wipe();
      }
      ready_ = true;
      SetStatus(proto::statusText(proto::Status::Success));
      owner_->RequestAutoLogon();
      break;
    }
  }
}

void HowdyCredential::SetStatus(const std::wstring& text) {
  status_ = text;
  if (events_) events_->SetFieldString(this, FID_STATUS, status_.c_str());
}

void HowdyCredential::ShowRetry(bool show) {
  retryVisible_ = show;
  if (events_) events_->SetFieldState(this, FID_RETRY, show ? CPFS_DISPLAY_IN_SELECTED_TILE : CPFS_HIDDEN);
}

void HowdyCredential::StartAuth() {
  if (running_ || ready_ || !EnsureWindow()) return;
  shared_ = std::make_shared<AuthShared>();
  shared_->hwnd = hwnd_;
  shared_->generation = ++generation_;
  shared_->scenario = cpus_ == CPUS_UNLOCK_WORKSTATION ? 2 : 1;
  running_ = true;
  attempted_ = true;
  ShowRetry(false);
  SetStatus(proto::statusText(proto::Status::Searching));
  auto* arg = new std::shared_ptr<AuthShared>(shared_);
  uintptr_t t = _beginthreadex(nullptr, 0, Worker, arg, 0, nullptr);
  if (!t) {
    delete arg;
    running_ = false;
    SetStatus(L"Face unlock unavailable. Use your PIN or password.");
    return;
  }
  if (worker_) CloseHandle(worker_);
  worker_ = reinterpret_cast<HANDLE>(t);
}

void HowdyCredential::StopAuth() {
  if (shared_) SetEvent(shared_->stop);  // worker exits promptly; it never touches `this`
  running_ = false;
  if (worker_) { CloseHandle(worker_); worker_ = nullptr; }
}

void HowdyCredential::Invalidate() {
  StopAuth();
  ready_ = false;
  attempted_ = false;
  password_.wipe();
  domain_.clear();
  user_.clear();
}

HRESULT HowdyCredential::Advise(ICredentialProviderCredentialEvents* e) {
  if (events_) events_->Release();
  events_ = e;
  if (events_) events_->AddRef();
  return S_OK;
}
HRESULT HowdyCredential::UnAdvise() {
  if (events_) { events_->Release(); events_ = nullptr; }
  return S_OK;
}

HRESULT HowdyCredential::SetSelected(BOOL* pbAutoLogon) {
  *pbAutoLogon = ready_ ? TRUE : FALSE;
  if (!ready_ && !running_ && !attempted_) StartAuth();
  return S_OK;
}
HRESULT HowdyCredential::SetDeselected() {
  if (running_) {
    StopAuth();
    attempted_ = false;
  }
  return S_OK;
}

HRESULT HowdyCredential::GetFieldState(DWORD id, CREDENTIAL_PROVIDER_FIELD_STATE* s, CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE* is) {
  if (id >= FID_COUNT) return E_INVALIDARG;
  *is = CPFIS_NONE;
  switch (id) {
    case FID_RETRY: *s = retryVisible_ ? CPFS_DISPLAY_IN_SELECTED_TILE : CPFS_HIDDEN; break;
    case FID_STATUS: *s = CPFS_DISPLAY_IN_SELECTED_TILE; break;
    default: *s = CPFS_DISPLAY_IN_BOTH; break;
  }
  return S_OK;
}

HRESULT HowdyCredential::GetStringValue(DWORD id, PWSTR* out) {
  switch (id) {
    case FID_TITLE: return SHStrDupW(L"Face unlock", out);
    case FID_STATUS: return SHStrDupW(status_.c_str(), out);
    case FID_RETRY: return SHStrDupW(L"Try face unlock again", out);
  }
  return E_INVALIDARG;
}

HRESULT HowdyCredential::GetBitmapValue(DWORD id, HBITMAP* out) {
  if (id != FID_IMAGE) return E_INVALIDARG;
  *out = MakeTileBitmap(128);
  return *out ? S_OK : E_OUTOFMEMORY;
}

HRESULT HowdyCredential::CommandLinkClicked(DWORD id) {
  if (id == FID_RETRY && !running_ && !ready_) { ShowRetry(false); StartAuth(); }
  return S_OK;
}

HRESULT HowdyCredential::GetSerialization(CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE* resp,
                                          CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION* cs, PWSTR*,
                                          CREDENTIAL_PROVIDER_STATUS_ICON*) {
  *resp = CPGSR_NO_CREDENTIAL_NOT_FINISHED;
  if (!ready_) return S_OK;
  BYTE* buf = nullptr;
  DWORD size = 0;
  ULONG pkg = 0;
  HRESULT hr = PackLogon(domain_, user_, password_, cpus_, &buf, &size);
  if (SUCCEEDED(hr)) hr = NegotiatePackage(&pkg);
  password_.wipe();  // our copy is no longer needed either way
  ready_ = false;
  if (FAILED(hr)) { if (buf) { SecureZeroMemory(buf, size); CoTaskMemFree(buf); } return S_OK; }
  cs->clsidCredentialProvider = CLSID_HowdyProvider;
  cs->rgbSerialization = buf;  // ownership passes to LogonUI
  cs->cbSerialization = size;
  cs->ulAuthenticationPackage = pkg;
  *resp = CPGSR_RETURN_CREDENTIAL_FINISHED;
  return S_OK;
}

HRESULT HowdyCredential::ReportResult(NTSTATUS st, NTSTATUS sub, PWSTR*, CREDENTIAL_PROVIDER_STATUS_ICON*) {
  if (st == 0) return S_OK;  // signed in
  owner_->CancelAutoLogon();  // never loop: one failed submit = back to manual
  ready_ = false;
  password_.wipe();
  const bool wrongPw = st == kStatusWrongPassword || sub == kStatusWrongPassword;
  HLOG_WARN("Windows rejected the face-unlock sign-in (status 0x%08X / 0x%08X)", unsigned(st), unsigned(sub));
  if (wrongPw) {
    NotifyRejected(domain_, user_, uint32_t(kStatusWrongPassword));
    SetStatus(L"Windows rejected the saved password. Sign in normally, then update it in Howdy.");
  } else {
    SetStatus(L"Face recognized, but Windows could not sign you in. Use your PIN or password.");
  }
  ShowRetry(!wrongPw);
  return S_OK;
}
