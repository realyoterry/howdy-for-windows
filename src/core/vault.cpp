#include "vault.hpp"
#include "paths.hpp"
#include "logger.hpp"
#include <windows.h>
#include <wincrypt.h>
#include <sddl.h>
#include <aclapi.h>
#include <fstream>
#include <vector>

namespace winhowdy::vault {

// Extra application entropy so raw vault blob cannot be trivially reused by another tool.
static const BYTE kEntropy[] = {
    0x57, 0x69, 0x6E, 0x48, 0x6F, 0x77, 0x64, 0x79,
    0x56, 0x31, 0x2D, 0x4B, 0x65, 0x79, 0x21, 0x9A
};

static void SecureZeroString(std::wstring& s) {
    if (!s.empty()) {
        SecureZeroMemory(s.data(), s.size() * sizeof(wchar_t));
    }
}

static std::vector<BYTE> PackStrings(const std::wstring& d,
                                     const std::wstring& u,
                                     const std::wstring& p) {
    auto append = [](std::vector<BYTE>& buf, const std::wstring& s) {
        uint32_t len = static_cast<uint32_t>(s.size());
        const BYTE* lenPtr = reinterpret_cast<const BYTE*>(&len);
        buf.insert(buf.end(), lenPtr, lenPtr + sizeof(len));
        if (len > 0) {
            const BYTE* dataPtr = reinterpret_cast<const BYTE*>(s.data());
            buf.insert(buf.end(), dataPtr, dataPtr + len * sizeof(wchar_t));
        }
    };
    std::vector<BYTE> out;
    out.reserve((d.size() + u.size() + p.size()) * 2 + 12);
    append(out, d);
    append(out, u);
    append(out, p);
    return out;
}

static bool UnpackStrings(const BYTE* data, size_t size, StoredCredential& out) {
    size_t pos = 0;
    auto read = [&](std::wstring& dest) -> bool {
        if (pos + sizeof(uint32_t) > size) return false;
        uint32_t len = 0;
        memcpy(&len, data + pos, sizeof(len));
        pos += sizeof(len);
        if (len > 1024) return false;
        size_t bytes = static_cast<size_t>(len) * sizeof(wchar_t);
        if (pos + bytes > size) return false;
        dest.assign(reinterpret_cast<const wchar_t*>(data + pos), len);
        pos += bytes;
        return true;
    };
    return read(out.domain) && read(out.username) && read(out.password);
}

static void RestrictVaultAcl(const std::wstring& path) {
    // Best-effort: restrict vault.dat to SYSTEM and Administrators only when elevated.
    PSECURITY_DESCRIPTOR pSD = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;FA;;;SY)(A;;FA;;;BA)", SDDL_REVISION_1, &pSD, nullptr)) {
        PACL pDacl = nullptr;
        BOOL daclPresent = FALSE;
        BOOL daclDefaulted = FALSE;
        if (GetSecurityDescriptorDacl(pSD, &daclPresent, &pDacl, &daclDefaulted) && daclPresent) {
            SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()),
                                  SE_FILE_OBJECT,
                                  DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                  nullptr, nullptr, pDacl, nullptr);
        }
        LocalFree(pSD);
    }
}

bool SaveCredential(const std::wstring& domain,
                    const std::wstring& username,
                    const std::wstring& password,
                    std::wstring* errorOut) {
    if (username.empty() || password.empty()) {
        if (errorOut) *errorOut = L"Username and password are required.";
        return false;
    }

    paths::EnsureDataDir();
    std::vector<BYTE> plain = PackStrings(domain, username, password);

    DATA_BLOB inBlob{ static_cast<DWORD>(plain.size()), plain.data() };
    DATA_BLOB entropyBlob{ static_cast<DWORD>(sizeof(kEntropy)), const_cast<BYTE*>(kEntropy) };
    DATA_BLOB outBlob{};

    BOOL ok = CryptProtectData(
        &inBlob,
        L"WinHowdyCredential",
        &entropyBlob,
        nullptr,
        nullptr,
        CRYPTPROTECT_UI_FORBIDDEN | CRYPTPROTECT_LOCAL_MACHINE,
        &outBlob);

    SecureZeroMemory(plain.data(), plain.size());

    if (!ok) {
        DWORD err = GetLastError();
        log::Error("CryptProtectData failed: " + std::to_string(err));
        if (errorOut) *errorOut = L"DPAPI encryption failed (error " + std::to_wstring(err) + L").";
        return false;
    }

    std::wstring path = paths::VaultPath();
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        LocalFree(outBlob.pbData);
        if (errorOut) *errorOut = L"Cannot write vault file. Try running as Administrator.";
        return false;
    }
    out.write(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    bool good = out.good();
    out.close();
    LocalFree(outBlob.pbData);

    if (good) {
        RestrictVaultAcl(path);
    } else if (errorOut) {
        *errorOut = L"Failed to flush vault file to disk.";
    }
    return good;
}

bool LoadCredential(StoredCredential& out, std::wstring* errorOut) {
    std::wstring path = paths::VaultPath();
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        if (errorOut) *errorOut = L"No stored Windows credential found.";
        return false;
    }
    std::streamsize sz = in.tellg();
    if (sz <= 0 || sz > 64 * 1024) {
        if (errorOut) *errorOut = L"Vault file is empty or corrupted.";
        return false;
    }
    in.seekg(0, std::ios::beg);
    std::vector<BYTE> enc(static_cast<size_t>(sz));
    if (!in.read(reinterpret_cast<char*>(enc.data()), sz)) {
        if (errorOut) *errorOut = L"Failed to read vault file.";
        return false;
    }

    DATA_BLOB inBlob{ static_cast<DWORD>(enc.size()), enc.data() };
    DATA_BLOB entropyBlob{ static_cast<DWORD>(sizeof(kEntropy)), const_cast<BYTE*>(kEntropy) };
    DATA_BLOB outBlob{};

    BOOL ok = CryptUnprotectData(
        &inBlob,
        nullptr,
        &entropyBlob,
        nullptr,
        nullptr,
        CRYPTPROTECT_UI_FORBIDDEN,
        &outBlob);

    if (!ok) {
        DWORD err = GetLastError();
        log::Error("CryptUnprotectData failed: " + std::to_string(err));
        if (errorOut) *errorOut = L"DPAPI decryption failed (error " + std::to_wstring(err) + L").";
        return false;
    }

    bool parsed = UnpackStrings(outBlob.pbData, outBlob.cbData, out);
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);

    if (!parsed) {
        SecureZeroString(out.password);
        if (errorOut) *errorOut = L"Vault format mismatch.";
        return false;
    }
    return true;
}

bool HasCredential() {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    return GetFileAttributesExW(paths::VaultPath().c_str(), GetFileExInfoStandard, &fad) &&
           fad.nFileSizeLow > 0;
}

bool ClearCredential() {
    std::wstring path = paths::VaultPath();
    if (!HasCredential()) return true;
    // Overwrite before delete
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) && fad.nFileSizeLow > 0) {
        std::vector<char> zeros(fad.nFileSizeLow, 0);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
            out.write(zeros.data(), zeros.size());
        }
    }
    return DeleteFileW(path.c_str()) != 0;
}

bool GetCurrentUserIdentity(std::wstring& domain, std::wstring& username, std::wstring& sid) {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        return false;
    }
    DWORD size = 0;
    GetTokenInformation(hToken, TokenUser, nullptr, 0, &size);
    if (size == 0) {
        CloseHandle(hToken);
        return false;
    }
    std::vector<BYTE> buf(size);
    if (!GetTokenInformation(hToken, TokenUser, buf.data(), size, &size)) {
        CloseHandle(hToken);
        return false;
    }
    CloseHandle(hToken);

    auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
    LPWSTR sidStr = nullptr;
    if (ConvertSidToStringSidW(tu->User.Sid, &sidStr) && sidStr) {
        sid = sidStr;
        LocalFree(sidStr);
    }

    wchar_t nameBuf[256]{}, domBuf[256]{};
    DWORD nameLen = 256, domLen = 256;
    SID_NAME_USE use{};
    if (LookupAccountSidW(nullptr, tu->User.Sid, nameBuf, &nameLen, domBuf, &domLen, &use)) {
        username = nameBuf;
        domain = domBuf;
        return true;
    }
    return false;
}

} // namespace winhowdy::vault
