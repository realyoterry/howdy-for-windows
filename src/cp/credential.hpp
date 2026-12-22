#pragma once
#include <windows.h>
#include <credentialprovider.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include "../core/config.hpp"

enum WinHowdyFieldId {
    WHFI_TITLE = 0,
    WHFI_STATUS = 1,
    WHFI_RETRY_LINK = 2,
    WHFI_CANCEL_LINK = 3,
    WHFI_NUM_FIELDS = 4
};

class WinHowdyCredential : public ICredentialProviderCredential2 {
public:
    WinHowdyCredential(CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus,
                       const std::wstring& userSid,
                       const winhowdy::AppConfig& config,
                       const winhowdy::ProfileStore& profiles,
                       ICredentialProviderEvents* providerEvents,
                       UINT_PTR adviseContext);
    virtual ~WinHowdyCredential();

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // ICredentialProviderCredential
    IFACEMETHODIMP Advise(ICredentialProviderCredentialEvents* pcpce) override;
    IFACEMETHODIMP UnAdvise() override;
    IFACEMETHODIMP SetSelected(BOOL* pbAutoLogon) override;
    IFACEMETHODIMP SetDeselected() override;
    IFACEMETHODIMP GetFieldState(DWORD dwFieldID,
                                 CREDENTIAL_PROVIDER_FIELD_STATE* pcpfs,
                                 CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE* pcpfis) override;
    IFACEMETHODIMP GetStringValue(DWORD dwFieldID, LPWSTR* ppwsz) override;
    IFACEMETHODIMP GetBitmapValue(DWORD dwFieldID, HBITMAP* phbmp) override;
    IFACEMETHODIMP GetCheckboxValue(DWORD dwFieldID, BOOL* pbChecked, LPWSTR* ppwszLabel) override;
    IFACEMETHODIMP GetComboBoxValueCount(DWORD dwFieldID, DWORD* pcItems, DWORD* pdwSelectedItem) override;
    IFACEMETHODIMP GetComboBoxValueAt(DWORD dwFieldID, DWORD dwItem, LPWSTR* ppwszItem) override;
    IFACEMETHODIMP GetSubmitButtonValue(DWORD dwFieldID, DWORD* pdwAdjacentTo) override;
    IFACEMETHODIMP SetStringValue(DWORD dwFieldID, LPCWSTR pwz) override;
    IFACEMETHODIMP SetCheckboxValue(DWORD dwFieldID, BOOL bChecked) override;
    IFACEMETHODIMP SetComboBoxSelectedValue(DWORD dwFieldID, DWORD dwSelectedItem) override;
    IFACEMETHODIMP CommandLinkClicked(DWORD dwFieldID) override;
    IFACEMETHODIMP GetSerialization(CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE* pcpgsr,
                                    CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION* pcpcs,
                                    LPWSTR* ppwszOptionalStatusText,
                                    CREDENTIAL_PROVIDER_STATUS_ICON* pcpsiOptionalStatusIcon) override;
    IFACEMETHODIMP ReportResult(NTSTATUS ntsStatus,
                                NTSTATUS ntsSubstatus,
                                LPWSTR* ppwszOptionalStatusText,
                                CREDENTIAL_PROVIDER_STATUS_ICON* pcpsiOptionalStatusIcon) override;

    // ICredentialProviderCredential2
    IFACEMETHODIMP GetUserSid(LPWSTR* ppszSid) override;

    // Control methods called by Provider
    void StartFaceScanIfEnabled();
    void StopFaceScan(bool waitForExit = true);
    bool ConsumeAutoSubmitFlag();
    bool IsCancelled() const { return m_cancelled.load(); }

private:
    void SetStatusText(const std::wstring& text);
    void SetFieldVisible(DWORD fieldId, bool visible);
    void ScanWorker();
    HRESULT PackKerbInteractiveLogon(CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION* pcpcs,
                                     const std::wstring& domain,
                                     const std::wstring& username,
                                     const std::wstring& password);

    std::atomic<LONG> m_refCount{1};
    CREDENTIAL_PROVIDER_USAGE_SCENARIO m_cpus;
    std::wstring m_userSid;
    winhowdy::AppConfig m_config;
    winhowdy::ProfileStore m_profiles;

    std::mutex m_mutex;
    ICredentialProviderEvents* m_providerEvents = nullptr;
    UINT_PTR m_adviseContext = 0;
    ICredentialProviderCredentialEvents* m_credEvents = nullptr;
    std::wstring m_fieldStrings[WHFI_NUM_FIELDS];

    std::thread m_scanThread;
    std::atomic<bool> m_stopRequested{false};
    std::atomic<bool> m_scanning{false};
    std::atomic<bool> m_cancelled{false};
    std::atomic<bool> m_autoSubmit{false};
    std::atomic<int> m_failedAttempts{0};

    std::wstring m_authDomain;
    std::wstring m_authUser;
    std::wstring m_authPassword;
};
