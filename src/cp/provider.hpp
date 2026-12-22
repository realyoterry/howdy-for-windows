#pragma once
#include <windows.h>
#include <credentialprovider.h>
#include <atomic>
#include <mutex>
#include <string>
#include "../core/config.hpp"

class WinHowdyCredential;

class WinHowdyProvider : public ICredentialProvider,
                         public ICredentialProviderSetUserArray {
public:
    WinHowdyProvider();
    virtual ~WinHowdyProvider();

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // ICredentialProvider
    IFACEMETHODIMP SetUsageScenario(CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, DWORD dwFlags) override;
    IFACEMETHODIMP SetSerialization(const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION* pcpcs) override;
    IFACEMETHODIMP Advise(ICredentialProviderEvents* pcpe, UINT_PTR upAdviseContext) override;
    IFACEMETHODIMP UnAdvise() override;
    IFACEMETHODIMP GetFieldDescriptorCount(DWORD* pdwCount) override;
    IFACEMETHODIMP GetFieldDescriptorAt(DWORD dwIndex, CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR** ppcpfd) override;
    IFACEMETHODIMP GetCredentialCount(DWORD* pdwCount, DWORD* pdwDefault, BOOL* pbAutoLogonWithDefault) override;
    IFACEMETHODIMP GetCredentialAt(DWORD dwIndex, ICredentialProviderCredential** ppcpc) override;

    // ICredentialProviderSetUserArray
    IFACEMETHODIMP SetUserArray(ICredentialProviderUserArray* users) override;

private:
    void RebuildCredential();

    std::atomic<LONG> m_refCount{1};
    CREDENTIAL_PROVIDER_USAGE_SCENARIO m_cpus = CPUS_INVALID;
    std::mutex m_mutex;

    winhowdy::AppConfig m_config;
    winhowdy::ProfileStore m_profiles;

    ICredentialProviderEvents* m_events = nullptr;
    UINT_PTR m_adviseContext = 0;
    ICredentialProviderUserArray* m_userArray = nullptr;
    std::wstring m_matchedUserSid;
    WinHowdyCredential* m_credential = nullptr;
};
