// howdy_provider.dll - Windows Credential Provider ("Face unlock" tile). Deliberately tiny:
// no ONNX, no camera, no Media Foundation. It only talks to the service over a SYSTEM-only pipe.
#include <windows.h>
#include <shlwapi.h>

#include <iterator>
#include <new>
#include <string>

#include "guid.h"
#include "provider.h"

LONG g_dllRefs = 0;
static HINSTANCE g_inst = nullptr;

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_inst = h;
    DisableThreadLibraryCalls(h);
  }
  return TRUE;
}

namespace {
class Factory : public IClassFactory {
 public:
  IFACEMETHODIMP_(ULONG) AddRef() override { return 2; }   // static lifetime
  IFACEMETHODIMP_(ULONG) Release() override { return 1; }
  IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    static const QITAB qit[] = {QITABENT(Factory, IClassFactory), {0}};
    return QISearch(this, qit, riid, ppv);
  }
  IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
    if (outer) return CLASS_E_NOAGGREGATION;
    auto* p = new (std::nothrow) HowdyProvider();
    if (!p) return E_OUTOFMEMORY;
    HRESULT hr = p->QueryInterface(riid, ppv);
    p->Release();
    return hr;
  }
  IFACEMETHODIMP LockServer(BOOL lock) override {
    if (lock) InterlockedIncrement(&g_dllRefs); else InterlockedDecrement(&g_dllRefs);
    return S_OK;
  }
};
Factory g_factory;

const wchar_t kCpKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\" HOWDY_CLSID_STRING;
const wchar_t kClsidKey[] = L"SOFTWARE\\Classes\\CLSID\\" HOWDY_CLSID_STRING;
}  // namespace

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv) {
  if (!IsEqualCLSID(clsid, CLSID_HowdyProvider)) return CLASS_E_CLASSNOTAVAILABLE;
  return g_factory.QueryInterface(riid, ppv);
}

STDAPI DllCanUnloadNow() { return g_dllRefs == 0 ? S_OK : S_FALSE; }

STDAPI DllRegisterServer() {
  wchar_t path[MAX_PATH * 2];
  if (!GetModuleFileNameW(g_inst, path, DWORD(std::size(path)))) return HRESULT_FROM_WIN32(GetLastError());
  const DWORD pathBytes = DWORD((wcslen(path) + 1) * sizeof(wchar_t));
  const wchar_t name[] = HOWDY_PROVIDER_NAME;
  const wchar_t apt[] = L"Apartment";
  LSTATUS s;
  if ((s = RegSetKeyValueW(HKEY_LOCAL_MACHINE, kClsidKey, nullptr, REG_SZ, name, sizeof name)) != ERROR_SUCCESS) return HRESULT_FROM_WIN32(s);
  std::wstring inproc = std::wstring(kClsidKey) + L"\\InprocServer32";
  if ((s = RegSetKeyValueW(HKEY_LOCAL_MACHINE, inproc.c_str(), nullptr, REG_SZ, path, pathBytes)) != ERROR_SUCCESS) return HRESULT_FROM_WIN32(s);
  if ((s = RegSetKeyValueW(HKEY_LOCAL_MACHINE, inproc.c_str(), L"ThreadingModel", REG_SZ, apt, sizeof apt)) != ERROR_SUCCESS) return HRESULT_FROM_WIN32(s);
  // Registering under "Credential Providers" is what makes LogonUI load us; install.ps1 does this last.
  if ((s = RegSetKeyValueW(HKEY_LOCAL_MACHINE, kCpKey, nullptr, REG_SZ, name, sizeof name)) != ERROR_SUCCESS) return HRESULT_FROM_WIN32(s);
  return S_OK;
}

STDAPI DllUnregisterServer() {
  RegDeleteTreeW(HKEY_LOCAL_MACHINE, kCpKey);
  RegDeleteTreeW(HKEY_LOCAL_MACHINE, kClsidKey);
  return S_OK;
}
