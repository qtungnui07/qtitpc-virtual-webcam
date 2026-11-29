// qtitpcwebcam — Media Foundation virtual camera provider process.
//
// Windows 11 22H2+ only. Registers the qtitpcwebcam Virtual Camera through
// MFCreateVirtualCamera and stays alive while qtitpcwebcam Desktop is running
// (the camera registration lives with this process). Exits when the desktop
// sets the shared shutdown event.
#include "VcMediaSource.h"
#include "../common/SharedFrameBuffer.h"

#include <cstdio>
#include <shellapi.h>

namespace {

bool IsWindows11_22H2OrLater() {
  OSVERSIONINFOEXW os{};
  os.dwOSVersionInfoSize = sizeof(os);
  DWORDLONG mask = 0;
  VER_SET_CONDITION(mask, VER_MAJORVERSION, VER_GREATER_EQUAL);
  VER_SET_CONDITION(mask, VER_MINORVERSION, VER_GREATER_EQUAL);
  VER_SET_CONDITION(mask, VER_BUILDNUMBER, VER_GREATER_EQUAL);
  os.dwMajorVersion = 10;
  os.dwMinorVersion = 0;
  os.dwBuildNumber = 22621;
  return VerifyVersionInfoW(&os, VER_MAJORVERSION | VER_MINORVERSION | VER_BUILDNUMBER,
                            mask) != FALSE;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (!IsWindows11_22H2OrLater()) {
    fwprintf(stderr,
             L"qtitpcwebcam MF virtual camera requires Windows 11 22H2 (build 22621) or newer.\n");
    return 2;
  }
  bool register_only = false;
  for (int i = 1; i < argc; ++i) {
    if (wcscmp(argv[i], L"--register-only") == 0) register_only = true;
  }

  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(hr)) return 3;
  hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
  if (FAILED(hr)) {
    CoUninitialize();
    return 4;
  }

  IMFVirtualCamera* camera = nullptr;
  hr = qtw::RegisterVirtualCamera(&camera);
  if (FAILED(hr)) {
    fwprintf(stderr, L"MFCreateVirtualCamera failed: 0x%08lX\n", hr);
    MFShutdown();
    CoUninitialize();
    return 5;
  }
  wprintf(L"qtitpcwebcam Virtual Camera (Media Foundation) registered.\n");

  if (!register_only) {
    // Stay alive while the desktop is running.
    HANDLE shutdown_event = OpenEventW(SYNCHRONIZE, FALSE, qtw::ipc::kShutdownEventName);
    HANDLE stop_events[2] = {shutdown_event, nullptr};
    // Also terminate on console close (Ctrl+C handled by CRT defaults).
    for (;;) {
      const DWORD wait = shutdown_event
                             ? WaitForMultipleObjects(1, stop_events, FALSE, 2000)
                             : WAIT_TIMEOUT;
      if (wait == WAIT_OBJECT_0) break;
      if (!qtw::ipc::ProducerAvailable() && shutdown_event == nullptr) break;
    }
    if (shutdown_event) CloseHandle(shutdown_event);
  }

  qtw::UnregisterVirtualCamera(camera);
  camera->Release();
  MFShutdown();
  CoUninitialize();
  wprintf(L"qtitpcwebcam MF virtual camera unregistered.\n");
  return 0;
}
