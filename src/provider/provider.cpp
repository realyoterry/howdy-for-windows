#include "provider.h"

#include <shlwapi.h>

#include <new>

#include "../common/config.h"
#include "../common/log.h"
#include "../common/protocol.h"
#include "../common/win_util.h"
#include "guid.h"

extern LONG g_dllRefs;

namespace {

const CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR kFields[FID_COUNT] = {
    {FID_IMAGE, CPFT_TILE_IMAGE, const_cast<LPWSTR>(L"Image"), GUID_NULL},
    {FID_TITLE, CPFT_LARGE_TEXT, const_cast<LPWSTR>(L"Title"), GUID_NULL},
    {FID_STATUS, CPFT_SMALL_TEXT, const_cast<LPWSTR>(L"Status"), GUID_NULL},
    {FID_RETRY, CPFT_COMMAND_LINK, const_cast<LPWSTR>(L"Retry"), GUID_NULL},
};

bool RegistryDisabled() {
  DWORD v = 0, n = sizeof v;
  LSTATUS status = RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\HowdyForWindows", L"Disabled", RRF_RT_REG_DWORD,
                                nullptr, &v, &n);
  if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) return false;
  return status != ERROR_SUCCESS || v != 0;
}

}  // namespace

HowdyProvider::HowdyProvider() { InterlockedIncrement(&g_dllRefs); }
HowdyProvider::~HowdyProvider() {
  if (cred_) { cred_->StopAuth(); cred_->Release(); }
  if (events_) events_->Release();
  InterlockedDecrement(&g_dllRefs);
}

ULONG HowdyProvider::AddRef() { return InterlockedIncrement(&ref_); }
ULONG HowdyProvider::Release() {
  LONG r = InterlockedDecrement(&ref_);
  if (r == 0) delete this;
  return r;
}
HRESULT HowdyProvider::QueryInterface(REFIID riid, void** ppv) {
  static const QITAB qit[] = {QITABENT(HowdyProvider, ICredentialProvider), {0}};
  return QISearch(this, qit, riid, ppv);
}

// Fail-safe: any reason we can't offer face unlock -> return E_NOTIMPL so LogonUI simply shows
// the normal PIN / password tiles.
HRESULT HowdyProvider::SetUsageScenario(CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, DWORD) {
  try {
    auto discardCredential = [this] {
      if (cred_) {
        cred_->Invalidate();
        cred_->Release();
        cred_ = nullptr;
      }
      cpus_ = CPUS_INVALID;
      autoLogon_ = false;
    };
    if (cpus_ != cpus) discardCredential();
    if (cpus != CPUS_LOGON && cpus != CPUS_UNLOCK_WORKSTATION) {
      discardCredential();
      return E_NOTIMPL;
    }
    if (GetSystemMetrics(SM_CLEANBOOT) != 0 || RegistryDisabled()) {
      discardCredential();
      return E_NOTIMPL;
    }
    howdy::Config cfg = howdy::Config::load(howdy::win::ConfigPath());
    if ((cpus == CPUS_UNLOCK_WORKSTATION && !cfg.unlock_enabled) || (cpus == CPUS_LOGON && !cfg.logon_enabled)) {
      discardCredential();
      return E_NOTIMPL;
    }
    if (!WaitNamedPipeW(howdy::proto::kAuthPipeName, NMPWAIT_NOWAIT) && GetLastError() == ERROR_FILE_NOT_FOUND) {
      howdy::log::init("provider");
      HLOG_WARN("service pipe not found; not offering face unlock");
      discardCredential();
      return E_NOTIMPL;  // service not running
    }
    howdy::log::init("provider");
    cpus_ = cpus;
    if (!cred_) cred_ = new (std::nothrow) HowdyCredential(this, cpus);
    return cred_ ? S_OK : E_OUTOFMEMORY;
  } catch (...) {
    if (cred_) {
      cred_->Invalidate();
      cred_->Release();
      cred_ = nullptr;
    }
    cpus_ = CPUS_INVALID;
    autoLogon_ = false;
    return E_NOTIMPL;
  }
}

HRESULT HowdyProvider::Advise(ICredentialProviderEvents* pcpe, UINT_PTR ctx) {
  if (events_) events_->Release();
  events_ = pcpe;
  if (events_) events_->AddRef();
  ctx_ = ctx;
  if (cred_) cred_->StartAuth();  // begin scanning as soon as the logon UI is up
  return S_OK;
}

HRESULT HowdyProvider::UnAdvise() {
  if (cred_) cred_->StopAuth();
  if (events_) { events_->Release(); events_ = nullptr; }
  return S_OK;
}

HRESULT HowdyProvider::GetFieldDescriptorCount(DWORD* pdwCount) {
  *pdwCount = FID_COUNT;
  return S_OK;
}

HRESULT HowdyProvider::GetFieldDescriptorAt(DWORD i, CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR** pp) {
  if (i >= FID_COUNT || !pp) return E_INVALIDARG;
  auto* d = static_cast<CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR*>(
      CoTaskMemAlloc(sizeof(CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR)));
  if (!d) return E_OUTOFMEMORY;
  *d = kFields[i];
  HRESULT hr = SHStrDupW(kFields[i].pszLabel, &d->pszLabel);
  if (FAILED(hr)) { CoTaskMemFree(d); return hr; }
  *pp = d;
  return S_OK;
}

HRESULT HowdyProvider::GetCredentialCount(DWORD* pdwCount, DWORD* pdwDefault, BOOL* pbAutoLogon) {
  *pdwCount = cred_ ? 1 : 0;
  *pdwDefault = (cred_ && autoLogon_) ? 0 : CREDENTIAL_PROVIDER_NO_DEFAULT;
  *pbAutoLogon = (cred_ && autoLogon_) ? TRUE : FALSE;
  return S_OK;
}

HRESULT HowdyProvider::GetCredentialAt(DWORD i, ICredentialProviderCredential** pp) {
  if (i != 0 || !cred_ || !pp) return E_INVALIDARG;
  cred_->AddRef();
  *pp = cred_;
  return S_OK;
}

void HowdyProvider::RequestAutoLogon() {
  autoLogon_ = true;
  if (events_) events_->CredentialsChanged(ctx_);
}
