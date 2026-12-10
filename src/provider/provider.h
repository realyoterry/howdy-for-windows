#pragma once
#include <windows.h>

#include <credentialprovider.h>

#include "credential.h"

class HowdyProvider : public ICredentialProvider {
 public:
  HowdyProvider();

  IFACEMETHODIMP_(ULONG) AddRef() override;
  IFACEMETHODIMP_(ULONG) Release() override;
  IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;

  IFACEMETHODIMP SetUsageScenario(CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, DWORD dwFlags) override;
  IFACEMETHODIMP SetSerialization(const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION*) override { return E_NOTIMPL; }
  IFACEMETHODIMP Advise(ICredentialProviderEvents* pcpe, UINT_PTR upAdviseContext) override;
  IFACEMETHODIMP UnAdvise() override;
  IFACEMETHODIMP GetFieldDescriptorCount(DWORD* pdwCount) override;
  IFACEMETHODIMP GetFieldDescriptorAt(DWORD dwIndex, CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR** ppcpfd) override;
  IFACEMETHODIMP GetCredentialCount(DWORD* pdwCount, DWORD* pdwDefault, BOOL* pbAutoLogonWithDefault) override;
  IFACEMETHODIMP GetCredentialAt(DWORD dwIndex, ICredentialProviderCredential** ppcpc) override;

  // Called by the credential (UI thread) once a face matched: asks LogonUI to auto-submit our tile.
  void RequestAutoLogon();
  void CancelAutoLogon() { autoLogon_ = false; }

 private:
  ~HowdyProvider();
  LONG ref_ = 1;
  CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus_ = CPUS_INVALID;
  HowdyCredential* cred_ = nullptr;
  ICredentialProviderEvents* events_ = nullptr;
  UINT_PTR ctx_ = 0;
  bool autoLogon_ = false;
};
