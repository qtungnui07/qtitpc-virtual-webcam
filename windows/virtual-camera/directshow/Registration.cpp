// qtitpcwebcam — DirectShow virtual camera DLL exports & registration.
//
// Registration strategy:
//  1. Write the COM CLSID key (InprocServer32) directly.
//  2. Register the filter in CLSID_VideoInputDeviceCategory through
//     IFilterMapper2::RegisterFilter, which creates the device moniker
//     Instance key and the FilterData blob automatically.
// No kernel driver, no test signing: a plain self-registered COM DLL.
#include "VcFilter.h"

#include <new>
#include <strsafe.h>
#include <uuids.h>

namespace qtw {

volatile LONG g_module_lock = 0;  // DLL lock count for DllCanUnloadNow

namespace {


// ---------------------------------------------------------------- class factory
class VcClassFactory : public IClassFactory {
 public:
  VcClassFactory() : ref_(1) {}
  ~VcClassFactory() = default;

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IClassFactory)) {
      *ppv = static_cast<IClassFactory*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&ref_); }
  ULONG STDMETHODCALLTYPE Release() override {
    const LONG r = InterlockedDecrement(&ref_);
    if (r == 0) delete this;
    return r;
  }
  HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* pUnkOuter, REFIID riid,
                                           void** ppvObject) override {
    if (!ppvObject) return E_POINTER;
    *ppvObject = nullptr;
    if (pUnkOuter) return CLASS_E_NOAGGREGATION;
    auto* filter = new (std::nothrow) VcSourceFilter();
    if (!filter) return E_OUTOFMEMORY;
    const HRESULT hr = filter->NonDelegatingQueryInterface(riid, ppvObject);
    filter->NonDelegatingRelease();
    return hr;
  }
  HRESULT STDMETHODCALLTYPE LockServer(BOOL fLock) override {
    if (fLock) {
      InterlockedIncrement(&g_module_lock);
    } else {
      InterlockedDecrement(&g_module_lock);
    }
    return S_OK;
  }

 private:
  LONG ref_;
};

// ---------------------------------------------------------------- registry helpers

HRESULT RegisterClsid(HMODULE self) {
  wchar_t path[MAX_PATH]{};
  if (!GetModuleFileNameW(self, path, MAX_PATH)) return HRESULT_FROM_WIN32(GetLastError());

  wchar_t key[256];
  StringCchPrintfW(key, 256, L"CLSID\\{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                   CLSID_qtitpcwebcamFilter.Data1, CLSID_qtitpcwebcamFilter.Data2,
                   CLSID_qtitpcwebcamFilter.Data3,
                   CLSID_qtitpcwebcamFilter.Data4[0], CLSID_qtitpcwebcamFilter.Data4[1],
                   CLSID_qtitpcwebcamFilter.Data4[2], CLSID_qtitpcwebcamFilter.Data4[3],
                   CLSID_qtitpcwebcamFilter.Data4[4], CLSID_qtitpcwebcamFilter.Data4[5],
                   CLSID_qtitpcwebcamFilter.Data4[6], CLSID_qtitpcwebcamFilter.Data4[7]);

  HKEY hk = nullptr;
  LONG r = RegCreateKeyExW(HKEY_CLASSES_ROOT, key, 0, nullptr, REG_OPTION_NON_VOLATILE,
                           KEY_WRITE, nullptr, &hk, nullptr);
  if (r != ERROR_SUCCESS) return HRESULT_FROM_WIN32(r);
  RegSetValueExW(hk, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(L"qtitpcwebcam Virtual Camera"),
                 static_cast<DWORD>((wcslen(L"qtitpcwebcam Virtual Camera") + 1) * sizeof(wchar_t)));
  HKEY hkServer = nullptr;
  r = RegCreateKeyExW(hk, L"InprocServer32", 0, nullptr, REG_OPTION_NON_VOLATILE,
                      KEY_WRITE, nullptr, &hkServer, nullptr);
  if (r != ERROR_SUCCESS) {
    RegCloseKey(hk);
    return HRESULT_FROM_WIN32(r);
  }
  RegSetValueExW(hkServer, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(path),
                 static_cast<DWORD>((wcslen(path) + 1) * sizeof(wchar_t)));
  RegSetValueExW(hkServer, L"ThreadingModel", 0, REG_SZ,
                 reinterpret_cast<const BYTE*>(L"Both"),
                 static_cast<DWORD>(5 * sizeof(wchar_t)));
  RegCloseKey(hkServer);
  RegCloseKey(hk);
  return S_OK;
}

void UnregisterClsid() {
  wchar_t key[256];
  StringCchPrintfW(key, 256, L"CLSID\\{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                   CLSID_qtitpcwebcamFilter.Data1, CLSID_qtitpcwebcamFilter.Data2,
                   CLSID_qtitpcwebcamFilter.Data3,
                   CLSID_qtitpcwebcamFilter.Data4[0], CLSID_qtitpcwebcamFilter.Data4[1],
                   CLSID_qtitpcwebcamFilter.Data4[2], CLSID_qtitpcwebcamFilter.Data4[3],
                   CLSID_qtitpcwebcamFilter.Data4[4], CLSID_qtitpcwebcamFilter.Data4[5],
                   CLSID_qtitpcwebcamFilter.Data4[6], CLSID_qtitpcwebcamFilter.Data4[7]);
  RegDeleteTreeW(HKEY_CLASSES_ROOT, key);
}

}  // namespace

}  // namespace qtw

using namespace qtw;

// ---------------------------------------------------------------- DLL exports

STDAPI_(BOOL) DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
  if (!ppv) return E_POINTER;
  if (rclsid != CLSID_qtitpcwebcamFilter) return CLASS_E_CLASSNOTAVAILABLE;
  // Per-call factory instance so host processes can release the DLL cleanly
  // (a leaked static reference would keep the DLL loaded forever).
  auto* factory = new (std::nothrow) VcClassFactory();
  if (!factory) return E_OUTOFMEMORY;
  const HRESULT hr = factory->QueryInterface(riid, ppv);
  factory->Release();
  return hr;
}

STDAPI DllCanUnloadNow() {
  if (g_qtw_object_count == 0 && g_module_lock == 0) {
    return S_OK;  // factory uses static storage; the loader decides
  }
  return S_FALSE;
}

STDAPI DllRegisterServer() {
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&DllRegisterServer), &self);
  if (!self) return E_FAIL;

  HRESULT hr = RegisterClsid(self);
  if (FAILED(hr)) return hr;

  IFilterMapper2* fm2 = nullptr;
  hr = CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER,
                        __uuidof(IFilterMapper2), reinterpret_cast<void**>(&fm2));
  if (FAILED(hr)) {
    UnregisterClsid();
    return hr;
  }

  REGFILTER2 rf{};
  rf.dwVersion = 1;  // uses the REGFILTERPINS union arm
  rf.dwMerit = MERIT_PREFERRED;

  REGPINTYPES types[1];
  types[0].clsMajorType = &MEDIATYPE_Video;
  types[0].clsMinorType = &GUID_NULL;  // == MEDIASUBTYPE_Null

  REGFILTERPINS pin{};
  pin.strName = const_cast<LPWSTR>(L"Output");
  pin.bRendered = TRUE;
  pin.bOutput = TRUE;
  pin.bZero = FALSE;
  pin.bMany = FALSE;
  pin.clsConnectsToFilter = nullptr;
  pin.strConnectsToPin = nullptr;
  pin.nMediaTypes = 1;
  pin.lpMediaType = types;

  rf.cPins = 1;
  rf.rgPins = &pin;

  hr = fm2->RegisterFilter(CLSID_qtitpcwebcamFilter, L"qtitpcwebcam Virtual Camera",
                           nullptr, &CLSID_VideoInputDeviceCategory,
                           L"qtitpcwebcam Virtual Camera", &rf);
  fm2->Release();
  if (FAILED(hr)) {
    UnregisterClsid();
    return hr;
  }
  return S_OK;
}

STDAPI DllUnregisterServer() {
  HRESULT hr = E_FAIL;
  IFilterMapper2* fm2 = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER,
                                 __uuidof(IFilterMapper2),
                                 reinterpret_cast<void**>(&fm2))) &&
      fm2) {
    hr = fm2->UnregisterFilter(&CLSID_VideoInputDeviceCategory,
                               L"qtitpcwebcam Virtual Camera", CLSID_qtitpcwebcamFilter);
    fm2->Release();
  }
  UnregisterClsid();
  return hr;
}
