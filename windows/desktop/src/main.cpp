// qtitpcwebcam Desktop — entry point.
#include <windows.h>

#include "MainWindow.h"
#include "../include/App.h"
#include "../include/Log.h"
#include "../include/Settings.h"

int WINAPI wWinMain(HINSTANCE hinstance, HINSTANCE, LPWSTR cmdline, int ncmdshow) {
  // Log to %APPDATA%\qtitpcwebcam\desktop.log
  qtw::Log::EnableFile(qtw::Settings::AppDataDir() + L"\\desktop.log");
  qtw::Log::Line("--- qtitpcwebcam Desktop launched ---");

  // Testability flag: --test-pin=NNNNNN (integration tests only).
  if (cmdline) {
    wchar_t* ctx = nullptr;
    wchar_t* arg = wcstok_s(cmdline, L" ", &ctx);
    while (arg) {
      if (wcsncmp(arg, L"--test-pin=", 11) == 0) {
        char pin[8] = {};
        WideCharToMultiByte(CP_UTF8, 0, arg + 11, -1, pin, sizeof(pin), nullptr, nullptr);
        qtw::App::Instance().SetTestPin(pin);
        qtw::Log::Line("test-pin hook enabled (automated pairing)");
      }
      arg = wcstok_s(nullptr, L" ", &ctx);
    }
  }

  if (!qtw::MainWindow::Instance().Create(hinstance, ncmdshow)) {
    MessageBoxW(nullptr, L"Failed to create the main window.", L"qtitpcwebcam", MB_ICONERROR);
    return 1;
  }
  if (!qtw::App::Instance().Start(qtw::MainWindow::Instance().Hwnd())) {
    MessageBoxW(nullptr, L"Failed to start the networking stack.", L"qtitpcwebcam",
                MB_ICONERROR);
    return 2;
  }

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  qtw::App::Instance().Stop();
  qtw::Log::Line("--- qtitpcwebcam Desktop exited ---");
  return 0;
}
