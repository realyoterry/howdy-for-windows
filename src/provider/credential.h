#pragma once
#include <windows.h>

#include <credentialprovider.h>

#include <memory>
#include <mutex>
#include <string>

#include "../common/secure.h"

class HowdyProvider;

enum FieldId : DWORD { FID_IMAGE = 0, FID_TITLE = 1, FID_STATUS = 2, FID_RETRY = 3, FID_COUNT = 4 };

// State shared with the worker thread. The thread only ever touches this object (never the
// Credential), so a stuck worker can't cause a use-after-free when LogonUI tears the tile down.
struct AuthShared {
  AuthShared() { stop = CreateEventW(nullptr, TRUE, FALSE, nullptr); }
  ~AuthShared() { if (stop) CloseHandle(stop); }
  HANDLE stop = nullptr;
  HWND hwnd = nullptr;
  DWORD generation = 0;
  int scenario = 2;
  std::mutex mu;
  std::wstring domain, user;
  howdy::SecureWString password;
};

class HowdyCredential : public ICredentialProviderCredential {
 public:
  HowdyCredential(HowdyProvider* owner, CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus);

  // IUnknown
  IFACEMETHODIMP_(ULONG) AddRef() override;
  IFACEMETHODIMP_(ULONG) Release() override;
  IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;

  // ICredentialProviderCredential
  IFACEMETHODIMP Advise(ICredentialProviderCredentialEvents* pcpce) override;
  IFACEMETHODIMP UnAdvise() override;
  IFACEMETHODIMP SetSelected(BOOL* pbAutoLogon) override;
  IFACEMETHODIMP SetDeselected() override;
  IFACEMETHODIMP GetFieldState(DWORD dwFieldID, CREDENTIAL_PROVIDER_FIELD_STATE* pcpfs,
                               CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE* pcpfis) override;
  IFACEMETHODIMP GetStringValue(DWORD dwFieldID, PWSTR* ppwsz) override;
  IFACEMETHODIMP GetBitmapValue(DWORD dwFieldID, HBITMAP* phbmp) override;
  IFACEMETHODIMP GetCheckboxValue(DWORD, BOOL*, PWSTR*) override { return E_NOTIMPL; }
  IFACEMETHODIMP GetSubmitButtonValue(DWORD, DWORD*) override { return E_NOTIMPL; }
  IFACEMETHODIMP GetComboBoxValueCount(DWORD, DWORD*, DWORD*) override { return E_NOTIMPL; }
  IFACEMETHODIMP GetComboBoxValueAt(DWORD, DWORD, PWSTR*) override { return E_NOTIMPL; }
  IFACEMETHODIMP SetStringValue(DWORD, PCWSTR) override { return E_NOTIMPL; }
  IFACEMETHODIMP SetCheckboxValue(DWORD, BOOL) override { return E_NOTIMPL; }
  IFACEMETHODIMP SetComboBoxSelectedValue(DWORD, DWORD) override { return E_NOTIMPL; }
  IFACEMETHODIMP CommandLinkClicked(DWORD dwFieldID) override;
  IFACEMETHODIMP GetSerialization(CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE* pcpgsr,
                                  CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION* pcpcs, PWSTR* ppwszOptionalStatusText,
                                  CREDENTIAL_PROVIDER_STATUS_ICON* pcpsiOptionalStatusIcon) override;
  IFACEMETHODIMP ReportResult(NTSTATUS ntsStatus, NTSTATUS ntsSubstatus, PWSTR* ppwszOptionalStatusText,
                              CREDENTIAL_PROVIDER_STATUS_ICON* pcpsiOptionalStatusIcon) override;

  // Called by the provider (UI thread)
  void StartAuth();
  void StopAuth();
  void Invalidate();

 private:
  ~HowdyCredential();
  static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
  void OnMessage(UINT msg, WPARAM wp, LPARAM lp);
  void SetStatus(const std::wstring& text);
  void ShowRetry(bool show);
  bool EnsureWindow();

  LONG ref_ = 1;
  HowdyProvider* owner_;  // not ref-counted; owner outlives its credential
  CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus_;
  ICredentialProviderCredentialEvents* events_ = nullptr;
  HWND hwnd_ = nullptr;
  std::shared_ptr<AuthShared> shared_;
  HANDLE worker_ = nullptr;
  DWORD generation_ = 0;
  bool running_ = false, ready_ = false, retryVisible_ = false, attempted_ = false;
  std::wstring status_ = L"Looking for you...";
  std::wstring domain_, user_;
  howdy::SecureWString password_;
};
