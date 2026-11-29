// qtitpcwebcam — main window (custom-drawn dark UI, no external GUI toolkit).
#ifndef QTITPCWEBCAM_MAINWINDOW_H
#define QTITPCWEBCAM_MAINWINDOW_H

#include <windows.h>

#include <string>
#include <vector>

namespace qtw {

class MainWindow {
 public:
  static MainWindow& Instance();

  // Registers the window class, creates the window, returns it.
  bool Create(HINSTANCE hinstance, int ncmdshow);
  HWND Hwnd() const { return hwnd_; }

  // Called by App event handlers (posted to the UI thread).
  void OnDeviceList();
  void OnSession(bool opened);
  void OnHello();
  void OnPairingSalt();
  void OnStreamState(bool streaming);
  void OnPairingResult(bool ok);
  void OnStats();

 private:
  MainWindow() = default;

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

  void Paint(HDC hdc);
  void PaintPanel(HDC hdc, const RECT& rc, const wchar_t* title);
  void PaintButtons(HDC hdc);
  void Layout();

  void OnLButtonDown(POINTS pt);
  void OnLButtonUp(POINTS pt);
  void OnMouseMove(POINTS pt);
  int HitButton(POINTS pt) const;

  void ShowPinDialog();
  void ShowSettingsDialog();
  void ShowLogDialog();
  void ShowManualConnectDialog();
  void AddTrayIcon();
  void RemoveTrayIcon();
  void MinimizeToTray();
  void UpdateTrayTip();

  HWND hwnd_ = nullptr;
  HINSTANCE hinst_ = nullptr;
  HICON app_icon_ = nullptr;

  // Button rectangles recomputed on layout/resize.
  struct UiButton {
    RECT rc;
    std::wstring label;
    int id;
  };
  std::vector<UiButton> buttons_;
  std::vector<UiButton> device_buttons_;  // per-device Connect buttons
  POINTS last_mouse_{-1, -1};
  int pressed_button_ = -1;
  int selected_device_ = -1;

  // Device rows cached between paints (index into App::Devices()).
  std::vector<std::pair<std::wstring, std::wstring>> device_rows_;

  bool streaming_ = false;
  bool session_open_ = false;
  bool pairing_pending_ = false;
};

// NV12 → BGRA conversion for the preview (BT.601, RGB32 output).
void Nv12ToBgra(const uint8_t* nv12, uint32_t w, uint32_t h, uint8_t* bgra);

}  // namespace qtw

#endif  // QTITPCWEBCAM_MAINWINDOW_H
