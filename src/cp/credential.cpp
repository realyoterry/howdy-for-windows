#include "credential.hpp"
#include "guid.hpp"
#include "../core/camera.hpp"
#include "../core/face_engine.hpp"
#include "../core/paths.hpp"
#include "../core/vault.hpp"
#include "../core/logger.hpp"
#include <shlwapi.h>
#include <ntsecapi.h>
#include <cstring>
#include <chrono>

extern std::atomic<LONG> g_dllRefCount;

WinHowdyCredential::WinHowdyCredential(CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus,
                                       const std::wstring& userSid,
                                       const winhowdy::AppConfig& config,
                                       const winhowdy::ProfileStore& profiles,
                                       ICredentialProviderEvents* providerEvents,
                                       UINT_PTR adviseContext)
    : m_cpus(cpus),
      m_userSid(userSid),
      m_config(config),
      m_profiles(profiles),
      m_providerEvents(providerEvents),
      m_adviseContext(adviseContext) {
    g_dllRefCount++;
    if (m_providerEvents) m_providerEvents->AddRef();

    m_fieldStrings[WHFI_TITLE] = L"WinHowdy Face Unlock";
    m_fieldStrings[WHFI_STATUS] = L"Ready to scan your face";
    m_fieldStrings[WHFI_RETRY_LINK] = L"Retry Face Scan";
    m_fieldStrings[WHFI_CANCEL_LINK] = L"Cancel / Use PIN";
}

WinHowdyCredential::~WinHowdyCredential() {
    StopFaceScan();
    if (!m_authPassword.empty()) {
        SecureZeroMemory(m_authPassword.data(), m_authPassword.size() * sizeof(wchar_t));
    }
    if (m_credEvents) {
        m_credEvents->Release();
        m_credEvents = nullptr;
    }
    if (m_providerEvents) {
        m_providerEvents->Release();
        m_providerEvents = nullptr;
    }
    g_dllRefCount--;
}

IFACEMETHODIMP WinHowdyCredential::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown ||
        riid == IID_ICredentialProviderCredential ||
        riid == IID_ICredentialProviderCredential2) {
        *ppv = static_cast<ICredentialProviderCredential2*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) WinHowdyCredential::AddRef() {
    return static_cast<ULONG>(++m_refCount);
}

IFACEMETHODIMP_(ULONG) WinHowdyCredential::Release() {
    LONG c = --m_refCount;
    if (c == 0) delete this;
    return static_cast<ULONG>(c);
}

IFACEMETHODIMP WinHowdyCredential::Advise(ICredentialProviderCredentialEvents* pcpce) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_credEvents) m_credEvents->Release();
    m_credEvents = pcpce;
    if (m_credEvents) m_credEvents->AddRef();
    return S_OK;
}

IFACEMETHODIMP WinHowdyCredential::UnAdvise() {
    StopFaceScan();
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_credEvents) {
        m_credEvents->Release();
        m_credEvents = nullptr;
    }
    return S_OK;
}

IFACEMETHODIMP WinHowdyCredential::SetSelected(BOOL* pbAutoLogon) {
    if (pbAutoLogon) *pbAutoLogon = FALSE;
    if (m_autoSubmit.load()) {
        if (pbAutoLogon) *pbAutoLogon = TRUE;
        return S_OK;
    }
    if (m_config.autoStartScan && !m_cancelled.load() && m_failedAttempts.load() < m_config.maxFailedAttempts) {
        StartFaceScanIfEnabled();
    }
    return S_OK;
}

IFACEMETHODIMP WinHowdyCredential::SetDeselected() {
    StopFaceScan(false); // Non-blocking on LogonUI thread
    return S_OK;
}

IFACEMETHODIMP WinHowdyCredential::GetFieldState(DWORD dwFieldID,
                                                 CREDENTIAL_PROVIDER_FIELD_STATE* pcpfs,
                                                 CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE* pcpfis) {
    if (!pcpfs || !pcpfis) return E_POINTER;
    switch (dwFieldID) {
    case WHFI_TITLE:
        *pcpfs = CPFS_DISPLAY_IN_BOTH;
        *pcpfis = CPFIS_NONE;
        return S_OK;
    case WHFI_STATUS:
        *pcpfs = CPFS_DISPLAY_IN_BOTH;
        *pcpfis = CPFIS_NONE;
        return S_OK;
    case WHFI_RETRY_LINK:
        *pcpfs = m_scanning.load() ? CPFS_HIDDEN : CPFS_DISPLAY_IN_SELECTED_TILE;
        *pcpfis = CPFIS_NONE;
        return S_OK;
    case WHFI_CANCEL_LINK:
        *pcpfs = m_scanning.load() ? CPFS_DISPLAY_IN_SELECTED_TILE : CPFS_HIDDEN;
        *pcpfis = CPFIS_NONE;
        return S_OK;
    default:
        return E_INVALIDARG;
    }
}

IFACEMETHODIMP WinHowdyCredential::GetStringValue(DWORD dwFieldID, LPWSTR* ppwsz) {
    if (!ppwsz) return E_POINTER;
    if (dwFieldID >= WHFI_NUM_FIELDS) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(m_mutex);
    return SHStrDupW(m_fieldStrings[dwFieldID].c_str(), ppwsz);
}

IFACEMETHODIMP WinHowdyCredential::GetBitmapValue(DWORD, HBITMAP* phbmp) {
    if (!phbmp) return E_POINTER;
    *phbmp = nullptr;
    return E_NOTIMPL;
}

IFACEMETHODIMP WinHowdyCredential::GetCheckboxValue(DWORD, BOOL*, LPWSTR*) {
    return E_NOTIMPL;
}

IFACEMETHODIMP WinHowdyCredential::GetComboBoxValueCount(DWORD, DWORD*, DWORD*) {
    return E_NOTIMPL;
}

IFACEMETHODIMP WinHowdyCredential::GetComboBoxValueAt(DWORD, DWORD, LPWSTR*) {
    return E_NOTIMPL;
}

IFACEMETHODIMP WinHowdyCredential::GetSubmitButtonValue(DWORD, DWORD*) {
    return E_NOTIMPL;
}

IFACEMETHODIMP WinHowdyCredential::SetStringValue(DWORD, LPCWSTR) {
    return E_NOTIMPL;
}

IFACEMETHODIMP WinHowdyCredential::SetCheckboxValue(DWORD, BOOL) {
    return E_NOTIMPL;
}

IFACEMETHODIMP WinHowdyCredential::SetComboBoxSelectedValue(DWORD, DWORD) {
    return E_NOTIMPL;
}

IFACEMETHODIMP WinHowdyCredential::CommandLinkClicked(DWORD dwFieldID) {
    if (dwFieldID == WHFI_RETRY_LINK) {
        m_failedAttempts.store(0);
        m_cancelled.store(false);
        StopFaceScan(true);
        StartFaceScanIfEnabled();
        return S_OK;
    }
    if (dwFieldID == WHFI_CANCEL_LINK) {
        m_cancelled.store(true);
        StopFaceScan(false); // Never block LogonUI thread!
        SetFieldVisible(WHFI_CANCEL_LINK, false);
        SetFieldVisible(WHFI_RETRY_LINK, true);
        SetStatusText(L"Cancelled — select Sign-in options below for PIN/Password.");
        ICredentialProviderEvents* pev = nullptr;
        UINT_PTR ctx = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            pev = m_providerEvents;
            ctx = m_adviseContext;
            if (pev) pev->AddRef();
        }
        if (pev) {
            pev->CredentialsChanged(ctx);
            pev->Release();
        }
        return S_OK;
    }
    return E_INVALIDARG;
}

IFACEMETHODIMP WinHowdyCredential::GetUserSid(LPWSTR* ppszSid) {
    if (!ppszSid) return E_POINTER;
    if (m_userSid.empty()) {
        *ppszSid = nullptr;
        return S_FALSE;
    }
    return SHStrDupW(m_userSid.c_str(), ppszSid);
}

void WinHowdyCredential::SetStatusText(const std::wstring& text) {
    ICredentialProviderCredentialEvents* ev = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_fieldStrings[WHFI_STATUS] = text;
        ev = m_credEvents;
        if (ev) ev->AddRef();
    }
    if (ev) {
        ev->SetFieldString(this, WHFI_STATUS, text.c_str());
        ev->Release();
    }
}

void WinHowdyCredential::SetFieldVisible(DWORD fieldId, bool visible) {
    ICredentialProviderCredentialEvents* ev = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ev = m_credEvents;
        if (ev) ev->AddRef();
    }
    if (ev) {
        ev->SetFieldState(this, fieldId, visible ? CPFS_DISPLAY_IN_SELECTED_TILE : CPFS_HIDDEN);
        ev->Release();
    }
}

void WinHowdyCredential::StartFaceScanIfEnabled() {
    if (!m_config.enabled) return;
    if (m_profiles.profiles.empty()) {
        SetStatusText(L"No face profile enrolled yet. Open WinHowdy UI.");
        return;
    }
    if (!winhowdy::vault::HasCredential()) {
        SetStatusText(L"Windows password not saved in WinHowdy Vault.");
        return;
    }
    if (m_scanning.exchange(true)) {
        return; // already scanning
    }

    if (m_scanThread.joinable()) {
        m_stopRequested.store(true);
        m_scanThread.join();
    }
    m_stopRequested.store(false);
    m_autoSubmit.store(false);
    SetFieldVisible(WHFI_CANCEL_LINK, true);
    SetFieldVisible(WHFI_RETRY_LINK, false);

    m_scanThread = std::thread([this]() {
        ScanWorker();
    });
}

void WinHowdyCredential::StopFaceScan(bool waitForExit) {
    m_stopRequested.store(true);
    if (waitForExit && m_scanThread.joinable()) {
        m_scanThread.join();
    }
    if (waitForExit) {
        m_scanning.store(false);
    }
}

bool WinHowdyCredential::ConsumeAutoSubmitFlag() {
    return m_autoSubmit.exchange(false);
}

void WinHowdyCredential::ScanWorker() {
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool shouldUninit = (hrCo == S_OK || hrCo == S_FALSE);

    auto cleanup = [&]() {
        m_scanning.store(false);
        SetFieldVisible(WHFI_CANCEL_LINK, false);
        SetFieldVisible(WHFI_RETRY_LINK, true);
        if (shouldUninit) CoUninitialize();
    };

    SetStatusText(L"Looking for your face...");
    winhowdy::log::Info("CP ScanWorker started");

    winhowdy::CameraCapture camera;
    std::wstring camErr;
    if (!camera.Open(m_config.cameraIndex, m_config.preferredCameraId, 640, 480, &camErr)) {
        winhowdy::log::Error("CP camera open failed");
        SetStatusText(camErr.empty() ? L"Camera unavailable. Use Password/PIN." : camErr);
        m_failedAttempts++;
        cleanup();
        return;
    }

    winhowdy::FaceEngine engine;
    std::wstring engErr;
    if (!engine.Initialize(winhowdy::paths::YuNetModelPath(),
                           winhowdy::paths::SFaceModelPath(), &engErr)) {
        camera.Close();
        SetStatusText(L"Face engine failed to load. Use Password/PIN.");
        m_failedAttempts++;
        cleanup();
        return;
    }

    // Warm up sensor auto-exposure
    winhowdy::FrameBGR frame, prevFrame;
    for (int i = 0; i < m_config.warmupFrames && !m_stopRequested.load(); ++i) {
        camera.ReadFrame(frame, 800);
    }

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(m_config.scanTimeoutSec);
    int consecutiveMatches = 0;
    bool livenessMotionSeen = (m_config.livenessMode == winhowdy::LivenessMode::Off);
    bool lowLightWarned = false;
    bool matched = false;

    while (!m_stopRequested.load() && std::chrono::steady_clock::now() < deadline) {
        if (!camera.ReadFrame(frame, 1000)) {
            continue;
        }

        float brightness = winhowdy::FaceEngine::ComputeBrightness(frame);
        if (!lowLightWarned && brightness < static_cast<float>(m_config.minBrightness)) {
            SetStatusText(L"Low light detected — looking for face...");
            lowLightWarned = true;
        }

        winhowdy::DetectedFace face;
        if (!engine.DetectBestFace(frame, face, 0.48f)) {
            consecutiveMatches = 0;
            prevFrame = frame;
            continue;
        }

        if (m_config.livenessMode != winhowdy::LivenessMode::Off && !prevFrame.empty()) {
            float delta = winhowdy::FaceEngine::ComputeFaceMotionDelta(prevFrame, frame, face);
            float minDelta = (m_config.livenessMode == winhowdy::LivenessMode::Strict) ? 0.012f : 0.004f;
            if (delta >= minDelta) {
                livenessMotionSeen = true;
            }
        }

        std::vector<float> emb;
        if (engine.ExtractEmbedding(frame, face, emb)) {
            auto res = winhowdy::FaceEngine::MatchAgainstStore(
                emb, m_profiles, m_config.matchThreshold, m_config.enrolledUsername);
            if (res.matched) {
                consecutiveMatches++;
                winhowdy::log::Info("CP match frame " + std::to_string(consecutiveMatches) +
                                    " score=" + std::to_string(res.bestScore));
                if (consecutiveMatches >= m_config.confirmFrames && livenessMotionSeen) {
                    matched = true;
                    break;
                }
            } else {
                consecutiveMatches = 0;
            }
        }

        prevFrame = frame;
    }

    // Release webcam hardware immediately
    camera.Close();

    if (m_stopRequested.load()) {
        cleanup();
        return;
    }

    if (!matched) {
        m_failedAttempts++;
        SetStatusText(L"Face not recognized. Click Retry or use Password/PIN.");
        winhowdy::log::Info("CP scan finished without match");
        cleanup();
        return;
    }

    // Decrypt stored Windows credential from DPAPI vault
    winhowdy::vault::StoredCredential cred;
    std::wstring vaultErr;
    if (!winhowdy::vault::LoadCredential(cred, &vaultErr)) {
        SetStatusText(L"Vault decryption failed. Use Password/PIN.");
        cleanup();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_authDomain = cred.domain;
        m_authUser = cred.username;
        m_authPassword = cred.password;
        if (!cred.password.empty()) {
            SecureZeroMemory(cred.password.data(), cred.password.size() * sizeof(wchar_t));
        }
    }

    SetStatusText(L"Face recognized — unlocking...");
    m_autoSubmit.store(true);

    ICredentialProviderEvents* pev = nullptr;
    UINT_PTR ctx = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        pev = m_providerEvents;
        ctx = m_adviseContext;
        if (pev) pev->AddRef();
    }
    if (pev) {
        pev->CredentialsChanged(ctx);
        pev->Release();
    }

    cleanup();
}

static void InitUnicodeStringCopy(UNICODE_STRING& dst, const std::wstring& src, BYTE*& cursor) {
    USHORT byteLen = static_cast<USHORT>(src.size() * sizeof(wchar_t));
    dst.Length = byteLen;
    dst.MaximumLength = byteLen;
    dst.Buffer = reinterpret_cast<PWSTR>(cursor);
    if (byteLen > 0) {
        memcpy(cursor, src.data(), byteLen);
        cursor += byteLen;
    }
}

HRESULT WinHowdyCredential::PackKerbInteractiveLogon(
    CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION* pcpcs,
    const std::wstring& domain,
    const std::wstring& username,
    const std::wstring& password) {
    if (!pcpcs) return E_POINTER;

    HANDLE lsaHandle = nullptr;
    NTSTATUS status = LsaConnectUntrusted(&lsaHandle);
    if (status != 0) return HRESULT_FROM_NT(status);

    LSA_STRING pkgName{};
    const char* name = "Negotiate";
    pkgName.Buffer = const_cast<PCHAR>(name);
    pkgName.Length = static_cast<USHORT>(strlen(name));
    pkgName.MaximumLength = pkgName.Length;

    ULONG authPkg = 0;
    status = LsaLookupAuthenticationPackage(lsaHandle, &pkgName, &authPkg);
    LsaDeregisterLogonProcess(lsaHandle);
    if (status != 0) return HRESULT_FROM_NT(status);

    const DWORD structSize = sizeof(KERB_INTERACTIVE_UNLOCK_LOGON);
    const DWORD domBytes = static_cast<DWORD>(domain.size() * sizeof(wchar_t));
    const DWORD usrBytes = static_cast<DWORD>(username.size() * sizeof(wchar_t));
    const DWORD pwdBytes = static_cast<DWORD>(password.size() * sizeof(wchar_t));
    const DWORD totalBytes = structSize + domBytes + usrBytes + pwdBytes;

    BYTE* buf = static_cast<BYTE*>(CoTaskMemAlloc(totalBytes));
    if (!buf) return E_OUTOFMEMORY;
    ZeroMemory(buf, totalBytes);

    auto* kiul = reinterpret_cast<KERB_INTERACTIVE_UNLOCK_LOGON*>(buf);
    kiul->Logon.MessageType = (m_cpus == CPUS_UNLOCK_WORKSTATION)
        ? KerbWorkstationUnlockLogon
        : KerbInteractiveLogon;

    BYTE* cursor = buf + structSize;
    InitUnicodeStringCopy(kiul->Logon.LogonDomainName, domain, cursor);
    InitUnicodeStringCopy(kiul->Logon.UserName, username, cursor);
    InitUnicodeStringCopy(kiul->Logon.Password, password, cursor);

    // Convert pointers to offsets relative to buffer start for LogonUI IPC
    kiul->Logon.LogonDomainName.Buffer =
        reinterpret_cast<PWSTR>(reinterpret_cast<BYTE*>(kiul->Logon.LogonDomainName.Buffer) - buf);
    kiul->Logon.UserName.Buffer =
        reinterpret_cast<PWSTR>(reinterpret_cast<BYTE*>(kiul->Logon.UserName.Buffer) - buf);
    kiul->Logon.Password.Buffer =
        reinterpret_cast<PWSTR>(reinterpret_cast<BYTE*>(kiul->Logon.Password.Buffer) - buf);

    pcpcs->ulAuthenticationPackage = authPkg;
    pcpcs->clsidCredentialProvider = CLSID_WinHowdyProvider;
    pcpcs->cbSerialization = totalBytes;
    pcpcs->rgbSerialization = buf;
    return S_OK;
}

IFACEMETHODIMP WinHowdyCredential::GetSerialization(
    CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE* pcpgsr,
    CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION* pcpcs,
    LPWSTR* ppwszOptionalStatusText,
    CREDENTIAL_PROVIDER_STATUS_ICON* pcpsiOptionalStatusIcon) {
    if (!pcpgsr || !pcpcs) return E_POINTER;

    *pcpgsr = CPGSR_NO_CREDENTIAL_NOT_FINISHED;
    if (ppwszOptionalStatusText) *ppwszOptionalStatusText = nullptr;
    if (pcpsiOptionalStatusIcon) *pcpsiOptionalStatusIcon = CPSI_NONE;

    std::wstring dom, usr, pwd;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        dom = m_authDomain;
        usr = m_authUser;
        pwd = m_authPassword;
    }

    if (usr.empty() || pwd.empty()) {
        if (ppwszOptionalStatusText) {
            SHStrDupW(L"Waiting for face recognition...", ppwszOptionalStatusText);
        }
        return S_OK;
    }

    HRESULT hr = PackKerbInteractiveLogon(pcpcs, dom, usr, pwd);
    SecureZeroMemory(pwd.data(), pwd.size() * sizeof(wchar_t));
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_authPassword.empty()) {
            SecureZeroMemory(m_authPassword.data(), m_authPassword.size() * sizeof(wchar_t));
            m_authPassword.clear();
        }
    }

    if (SUCCEEDED(hr)) {
        *pcpgsr = CPGSR_RETURN_CREDENTIAL_FINISHED;
        return S_OK;
    }

    if (ppwszOptionalStatusText) {
        SHStrDupW(L"Credential serialization failed. Use Password/PIN.", ppwszOptionalStatusText);
    }
    if (pcpsiOptionalStatusIcon) *pcpsiOptionalStatusIcon = CPSI_ERROR;
    *pcpgsr = CPGSR_NO_CREDENTIAL_FINISHED;
    return hr;
}

IFACEMETHODIMP WinHowdyCredential::ReportResult(
    NTSTATUS ntsStatus,
    NTSTATUS,
    LPWSTR* ppwszOptionalStatusText,
    CREDENTIAL_PROVIDER_STATUS_ICON* pcpsiOptionalStatusIcon) {
    if (ppwszOptionalStatusText) *ppwszOptionalStatusText = nullptr;
    if (pcpsiOptionalStatusIcon) *pcpsiOptionalStatusIcon = CPSI_NONE;

    if (ntsStatus != 0) {
        m_failedAttempts++;
        if (ppwszOptionalStatusText) {
            SHStrDupW(L"Windows rejected the stored password. Update it in WinHowdy UI.",
                      ppwszOptionalStatusText);
        }
        if (pcpsiOptionalStatusIcon) *pcpsiOptionalStatusIcon = CPSI_ERROR;
    }
    return S_OK;
}
