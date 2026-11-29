// qtitpcwebcam — integration test: enumerates DirectShow video capture
// devices and verifies "qtitpcwebcam Virtual Camera" is present.
// Read-only; does not require admin (the filter must already be registered).
#include <windows.h>

#include <dshow.h>

#include <cstdio>
#include <cstring>

namespace {

bool FindVirtualCamera() {
  ICreateDevEnum* dev_enum = nullptr;
  HRESULT hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ICreateDevEnum, reinterpret_cast<void**>(&dev_enum));
  if (FAILED(hr)) {
    printf("  SystemDeviceEnum create failed hr=0x%08lX\n", hr);
    return false;
  }
  IEnumMoniker* enum_moniker = nullptr;
  hr = dev_enum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &enum_moniker, 0);
  dev_enum->Release();
  if (hr == S_FALSE) {  // empty category
    printf("  capture device list is EMPTY\n");
    return false;
  }
  if (FAILED(hr)) {
    printf("  CreateClassEnumerator failed hr=0x%08lX\n", hr);
    return false;
  }

  bool found = false;
  IMoniker* moniker = nullptr;
  while (enum_moniker->Next(1, &moniker, nullptr) == S_OK) {
    IPropertyBag* bag = nullptr;
    if (SUCCEEDED(moniker->BindToStorage(nullptr, nullptr, IID_IPropertyBag,
                                         reinterpret_cast<void**>(&bag)))) {
      VARIANT var;
      VariantInit(&var);
      if (SUCCEEDED(bag->Read(L"FriendlyName", &var, nullptr))) {
        printf("  device: %ls", var.bstrVal);
        if (wcscmp(var.bstrVal, L"qtitpcwebcam Virtual Camera") == 0) {
          printf("   <-- FOUND");
          found = true;
        }
        printf("\n");
        VariantClear(&var);
      }
      bag->Release();
    }
    moniker->Release();
  }
  enum_moniker->Release();
  return found;
}

}  // namespace

int main() {
  printf("Enumerating DirectShow video capture devices...\n");
  if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 2;
  const bool found = FindVirtualCamera();
  CoUninitialize();
  if (found) {
    printf("PASS: qtitpcwebcam Virtual Camera is enumerated\n");
    return 0;
  }
  printf("FAIL: qtitpcwebcam Virtual Camera not found (is the filter registered?)\n");
  return 1;
}
