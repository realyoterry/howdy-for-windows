#include "paths.hpp"
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <vector>

namespace winhowdy::paths {

static HMODULE CurrentModuleHandle() {
    HMODULE hMod = nullptr;
    GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&CurrentModuleHandle),
        &hMod);
    return hMod;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::wstring DataDir() {
    PWSTR programData = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &programData)) && programData) {
        base = programData;
        CoTaskMemFree(programData);
    } else {
        base = L"C:\\ProgramData";
    }
    return base + L"\\WinHowdy";
}

std::wstring ConfigPath()   { return DataDir() + L"\\config.json"; }
std::wstring ProfilesPath() { return DataDir() + L"\\profiles.json"; }
std::wstring VaultPath()    { return DataDir() + L"\\vault.dat"; }
std::wstring LogPath()      { return DataDir() + L"\\winhowdy.log"; }

std::wstring ModuleDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(CurrentModuleHandle(), buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return L".";
    PathRemoveFileSpecW(buf);
    return buf;
}

std::wstring ModelsDir() {
    std::wstring local = ModuleDir() + L"\\models";
    if (PathFileExistsW((local + L"\\yunet.onnx").c_str())) {
        return local;
    }
    std::wstring parent = ModuleDir() + L"\\..\\..\\models";
    if (PathFileExistsW((parent + L"\\yunet.onnx").c_str())) {
        return parent;
    }
    PWSTR programFiles = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &programFiles)) && programFiles) {
        std::wstring pf = std::wstring(programFiles) + L"\\WinHowdy\\models";
        CoTaskMemFree(programFiles);
        return pf;
    }
    return L"C:\\Program Files\\WinHowdy\\models";
}

std::wstring YuNetModelPath() { return ModelsDir() + L"\\yunet.onnx"; }
std::wstring SFaceModelPath() { return ModelsDir() + L"\\sface.onnx"; }

bool EnsureDataDir() {
    std::wstring dir = DataDir();
    int res = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    return res == ERROR_SUCCESS || res == ERROR_ALREADY_EXISTS || res == ERROR_FILE_EXISTS;
}

bool IsCredentialProviderInstalled() {
    const wchar_t* kKey =
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\"
        L"{A7C8E4B2-5F19-4D3A-9C61-2B8E4F7D0A15}";
    HKEY hKey = nullptr;
    LONG rc = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kKey, 0, KEY_READ, &hKey);
    if (rc == ERROR_SUCCESS) {
        RegCloseKey(hKey);
        return true;
    }
    return false;
}

} // namespace winhowdy::paths
