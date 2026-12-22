#include "provider.hpp"
#include "credential.hpp"
#include "guid.hpp"
#include "../core/paths.hpp"
#include "../core/logger.hpp"
#include <shlwapi.h>

extern std::atomic<LONG> g_dllRefCount;

struct FieldDescDef {
    DWORD fieldId;
    CREDENTIAL_PROVIDER_FIELD_TYPE type;
    LPCWSTR label;
};

static const FieldDescDef kFieldDescs[WHFI_NUM_FIELDS] = {
    { WHFI_TITLE,       CPFT_LARGE_TEXT,   L"WinHowdy" },
    { WHFI_STATUS,      CPFT_SMALL_TEXT,   L"Status" },
    { WHFI_RETRY_LINK,  CPFT_COMMAND_LINK, L"Retry Face Scan" },
    { WHFI_CANCEL_LINK, CPFT_COMMAND_LINK, L"Cancel / Use PIN" }
};

WinHowdyProvider::WinHowdyProvider() {
    g_dllRefCount++;
    m_config.Load(winhowdy::paths::ConfigPath());
    m_profiles.Load(winhowdy::paths::ProfilesPath());
}

WinHowdyProvider::~WinHowdyProvider() {
    UnAdvise();
    if (m_credential) {
        m_credential->Release();
        m_credential = nullptr;
    }
    if (m_userArray) {
        m_userArray->Release();
        m_userArray = nullptr;
    }
    g_dllRefCount--;
}

IFACEMETHODIMP WinHowdyProvider::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_ICredentialProvider) {
        *ppv = static_cast<ICredentialProvider*>(this);
        AddRef();
        return S_OK;
    }
    if (riid == IID_ICredentialProviderSetUserArray) {
        *ppv = static_cast<ICredentialProviderSetUserArray*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) WinHowdyProvider::AddRef() {
    return static_cast<ULONG>(++m_refCount);
}

IFACEMETHODIMP_(ULONG) WinHowdyProvider::Release() {
    LONG c = --m_refCount;
    if (c == 0) delete this;
    return static_cast<ULONG>(c);
}

IFACEMETHODIMP WinHowdyProvider::SetUsageScenario(CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, DWORD) {
    m_config.Load(winhowdy::paths::ConfigPath());
    m_profiles.Load(winhowdy::paths::ProfilesPath());

    if (!m_config.enabled) {
        return E_NOTIMPL;
    }

    switch (cpus) {
    case CPUS_LOGON:
        if (!m_config.enableOnLogon) return E_NOTIMPL;
        m_cpus = cpus;
        return S_OK;
    case CPUS_UNLOCK_WORKSTATION:
        if (!m_config.enableOnUnlock) return E_NOTIMPL;
        m_cpus = cpus;
        return S_OK;
    default:
        return E_NOTIMPL;
    }
}

IFACEMETHODIMP WinHowdyProvider::SetSerialization(const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION*) {
    return E_NOTIMPL;
}

IFACEMETHODIMP WinHowdyProvider::Advise(ICredentialProviderEvents* pcpe, UINT_PTR upAdviseContext) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_events) m_events->Release();
    m_events = pcpe;
    m_adviseContext = upAdviseContext;
    if (m_events) m_events->AddRef();
    return S_OK;
}

IFACEMETHODIMP WinHowdyProvider::UnAdvise() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_credential) {
        m_credential->StopFaceScan();
    }
    if (m_events) {
        m_events->Release();
        m_events = nullptr;
    }
    m_adviseContext = 0;
    return S_OK;
}

IFACEMETHODIMP WinHowdyProvider::GetFieldDescriptorCount(DWORD* pdwCount) {
    if (!pdwCount) return E_POINTER;
    *pdwCount = WHFI_NUM_FIELDS;
    return S_OK;
}

IFACEMETHODIMP WinHowdyProvider::GetFieldDescriptorAt(DWORD dwIndex, CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR** ppcpfd) {
    if (!ppcpfd) return E_POINTER;
    if (dwIndex >= WHFI_NUM_FIELDS) return E_INVALIDARG;

    auto* desc = static_cast<CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR*>(
        CoTaskMemAlloc(sizeof(CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR)));
    if (!desc) return E_OUTOFMEMORY;

    desc->dwFieldID = kFieldDescs[dwIndex].fieldId;
    desc->cpft = kFieldDescs[dwIndex].type;
    desc->guidFieldType = GUID_NULL;
    HRESULT hr = SHStrDupW(kFieldDescs[dwIndex].label, &desc->pszLabel);
    if (FAILED(hr)) {
        CoTaskMemFree(desc);
        return hr;
    }
    *ppcpfd = desc;
    return S_OK;
}

IFACEMETHODIMP WinHowdyProvider::SetUserArray(ICredentialProviderUserArray* users) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_userArray) m_userArray->Release();
    m_userArray = users;
    if (m_userArray) m_userArray->AddRef();

    m_matchedUserSid.clear();
    if (!m_userArray) return S_OK;

    DWORD count = 0;
    if (FAILED(m_userArray->GetCount(&count)) || count == 0) return S_OK;

    std::wstring targetSid = winhowdy::paths::Utf8ToWide(m_config.enrolledSid);
    std::wstring fallbackSid;

    for (DWORD i = 0; i < count; ++i) {
        ICredentialProviderUser* user = nullptr;
        if (SUCCEEDED(m_userArray->GetAt(i, &user)) && user) {
            LPWSTR sid = nullptr;
            if (SUCCEEDED(user->GetSid(&sid)) && sid) {
                if (fallbackSid.empty()) fallbackSid = sid;
                if (!targetSid.empty() && _wcsicmp(sid, targetSid.c_str()) == 0) {
                    m_matchedUserSid = sid;
                }
                CoTaskMemFree(sid);
            }
            user->Release();
        }
    }
    if (m_matchedUserSid.empty()) {
        m_matchedUserSid = fallbackSid;
    }
    return S_OK;
}

void WinHowdyProvider::RebuildCredential() {
    if (m_credential) {
        m_credential->StopFaceScan();
        m_credential->Release();
        m_credential = nullptr;
    }
    m_credential = new WinHowdyCredential(
        m_cpus, m_matchedUserSid, m_config, m_profiles, m_events, m_adviseContext);
}

IFACEMETHODIMP WinHowdyProvider::GetCredentialCount(DWORD* pdwCount,
                                                    DWORD* pdwDefault,
                                                    BOOL* pbAutoLogonWithDefault) {
    if (!pdwCount || !pdwDefault || !pbAutoLogonWithDefault) return E_POINTER;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_credential) {
        RebuildCredential();
    }

    *pdwCount = 1;
    *pdwDefault = 0;
    *pbAutoLogonWithDefault = m_credential->ConsumeAutoSubmitFlag() ? TRUE : FALSE;

    if (!*pbAutoLogonWithDefault && m_config.autoStartScan && !m_credential->IsCancelled()) {
        m_credential->StartFaceScanIfEnabled();
    }
    return S_OK;
}

IFACEMETHODIMP WinHowdyProvider::GetCredentialAt(DWORD dwIndex, ICredentialProviderCredential** ppcpc) {
    if (!ppcpc) return E_POINTER;
    if (dwIndex != 0) return E_INVALIDARG;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_credential) {
        RebuildCredential();
    }
    return m_credential->QueryInterface(IID_PPV_ARGS(ppcpc));
}
