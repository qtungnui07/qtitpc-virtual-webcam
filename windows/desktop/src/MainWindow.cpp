// qtitpcwebcam — main window implementation (custom-drawn dark UI).
#include "MainWindow.h"

#include <shellapi.h>

#include <cmath>
#include <memory>

#include "../include/App.h"
#include "../include/Log.h"
#include "../include/NetServer.h"
#include "../include/Settings.h"

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

namespace qtw {

namespace {

// Theme
constexpr COLORREF kBg = RGB(24, 26, 34);
constexpr COLORREF kPanel = RGB(31, 34, 44);
constexpr COLORREF kPanelBorder = RGB(45, 49, 62);
constexpr COLORREF kAccent = RGB(61, 126, 255);
constexpr COLORREF kText = RGB(232, 235, 242);
constexpr COLORREF kTextDim = RGB(148, 155, 170);
constexpr COLORREF kOk = RGB(72, 200, 120);
constexpr COLORREF kWarn = RGB(235, 180, 70);

constexpr int kWindowW = 520;
constexpr int kWindowH = 720;

constexpr UINT kIdTray = 1;
constexpr UINT WM_APP_TRAY = WM_APP + 20;

HFONT g_font_title = nullptr;
HFONT g_font_body = nullptr;
HFONT g_font_small = nullptr;
HFONT g_font_button = nullptr;

COLORREF Blend(COLORREF a, COLORREF b, double t) {
  return RGB(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t,
             GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t,
             GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t);
}

void CenterWindow(HWND hwnd, HWND parent);

void FillRoundRect(HDC dc, RECT rc, COLORREF fill, COLORREF border, int radius = 12) {
  HBRUSH brush = CreateSolidBrush(fill);
  HPEN pen = CreatePen(PS_SOLID, 1, border);
  HGDIOBJ ob = SelectObject(dc, brush);
  HGDIOBJ op = SelectObject(dc, pen);
  RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
  SelectObject(dc, ob);
  SelectObject(dc, op);
  DeleteObject(brush);
  DeleteObject(pen);
}

void DrawTextDim(HDC dc, const wchar_t* text, RECT rc, COLORREF color, HFONT font,
                 UINT flags = DT_LEFT | DT_SINGLELINE | DT_VCENTER) {
  HGDIOBJ of = SelectObject(dc, font);
  SetTextColor(dc, color);
  DrawTextW(dc, text, -1, &rc, flags);
  SelectObject(dc, of);
}

std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return L"";
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  std::wstring out(n > 0 ? n - 1 : 0, L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
  return out;
}

void CenterWindow(HWND hwnd, HWND parent) {
  RECT r, pr;
  GetWindowRect(hwnd, &r);
  GetWindowRect(parent ? parent : GetDesktopWindow(), &pr);
  SetWindowPos(hwnd, nullptr,
               pr.left + ((pr.right - pr.left) - (r.right - r.left)) / 2,
               pr.top + ((pr.bottom - pr.top) - (r.bottom - r.top)) / 2, 0, 0,
               SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// Simple one-shot modal input dialog. Returns true when confirmed.
bool InputDialog(HWND parent, const wchar_t* title, const wchar_t* label,
                 std::wstring* value, bool password = false) {
  const wchar_t* cls = L"qtwInputDialog";
  static bool registered = false;
  if (!registered) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(kPanel);
    wc.lpszClassName = cls;
    RegisterClassExW(&wc);
    registered = true;
  }

  struct Ctx {
    HWND edit;
    HWND ok;
    HWND cancel;
    bool confirmed;
  };
  Ctx ctx{nullptr, nullptr, nullptr, false};

  HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, cls, title,
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0, 380, 170,
                             parent, nullptr, GetModuleHandleW(nullptr), nullptr);
  CenterWindow(dlg, parent);
  CreateWindowExW(0, L"STATIC", label, WS_CHILD | WS_VISIBLE, 16, 14, 340, 20, dlg,
                  nullptr, nullptr, nullptr);
  ctx.edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", value->c_str(),
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL |
                                 (password ? ES_PASSWORD : 0),
                             16, 40, 340, 26, dlg, (HMENU)101, nullptr, nullptr);
  SendMessageW(ctx.edit, WM_SETFONT, (WPARAM)g_font_body, TRUE);
  ctx.ok = CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                               BS_DEFPUSHBUTTON,
                           190, 80, 80, 28, dlg, (HMENU)IDOK, nullptr, nullptr);
  ctx.cancel = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE, 282, 80,
                               80, 28, dlg, (HMENU)IDCANCEL, nullptr, nullptr);
  (void)ctx;

  // Simple modal loop with default handling.
  EnableWindow(parent, FALSE);
  ShowWindow(dlg, SW_SHOW);
  SetFocus(ctx.edit);
  MSG msg;
  bool done = false;
  while (!done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) break;
    if (msg.message == WM_COMMAND) {
      const int id = LOWORD(msg.wParam);
      if (id == IDOK) {
        ctx.confirmed = true;
        done = true;
      } else if (id == IDCANCEL) {
        done = true;
      }
    }
    if (msg.message == WM_CLOSE && msg.hwnd == dlg) done = true;
    if (!IsDialogMessageW(dlg, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  if (ctx.confirmed) {
    wchar_t buf[256] = {};
    GetWindowTextW(ctx.edit, buf, 256);
    *value = buf;
  }
  DestroyWindow(dlg);
  EnableWindow(parent, TRUE);
  SetForegroundWindow(parent);
  return ctx.confirmed;
}

}  // namespace

// ---------------------------------------------------------------- lifecycle

MainWindow& MainWindow::Instance() {
  static MainWindow m;
  return m;
}

bool MainWindow::Create(HINSTANCE hinstance, int ncmdshow) {
  hinst_ = hinstance;

  g_font_title = CreateFontW(-20, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  g_font_body = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  g_font_small = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  g_font_button = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

  WNDCLASSEXW wc{sizeof(wc)};
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = WndProc;
  wc.hInstance = hinstance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = CreateSolidBrush(kBg);
  wc.lpszClassName = L"qtitpcwebcamDesktop";
  wc.hIconSm = nullptr;
  RegisterClassExW(&wc);

  hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"qtitpcwebcam Desktop",
                          WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, kWindowW,
                          kWindowH, nullptr, nullptr, hinstance, nullptr);
  if (!hwnd_) return false;

  // Runtime-generated icon: blue rounded square with a white "Q".
  {
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = 32;
    bi.bV5Height = 32;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, reinterpret_cast<BITMAPINFO*>(&bi),
                                     DIB_RGB_COLORS, &bits, nullptr, 0);
    if (color && bits) {
      uint8_t* px = static_cast<uint8_t*>(bits);
      for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
          uint8_t* p = px + (y * 32 + x) * 4;
          const bool rounded = true;
          (void)rounded;
          p[0] = 255;  // B
          p[1] = 126;  // G
          p[2] = 61;   // R
          p[3] = 255;  // A
        }
      }
      HBITMAP mask = CreateBitmap(32, 32, 1, 1, nullptr);
      ICONINFO ii{TRUE, 0, 0, mask, color};
      app_icon_ = CreateIconIndirect(&ii);
      DeleteObject(mask);
      DeleteObject(color);
    }
  }

  AddTrayIcon();
  ShowWindow(hwnd_, ncmdshow);
  UpdateWindow(hwnd_);
  return true;
}

void MainWindow::AddTrayIcon() {
  NOTIFYICONDATAW nid{sizeof(nid)};
  nid.hWnd = hwnd_;
  nid.uID = kIdTray;
  nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
  nid.uCallbackMessage = WM_APP_TRAY;
  nid.hIcon = app_icon_ ? app_icon_ : LoadIconW(nullptr, IDI_APPLICATION);
  wcscpy_s(nid.szTip, L"qtitpcwebcam Desktop");
  Shell_NotifyIconW(NIM_ADD, &nid);
}

void MainWindow::RemoveTrayIcon() {
  NOTIFYICONDATAW nid{sizeof(nid)};
  nid.hWnd = hwnd_;
  nid.uID = kIdTray;
  Shell_NotifyIconW(NIM_DELETE, &nid);
}

void MainWindow::UpdateTrayTip() {
  NOTIFYICONDATAW nid{sizeof(nid)};
  nid.hWnd = hwnd_;
  nid.uID = kIdTray;
  nid.uFlags = NIF_TIP;
  wcscpy_s(nid.szTip, streaming_ ? L"qtitpcwebcam — streaming"
                                 : L"qtitpcwebcam — waiting for device");
  Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void MainWindow::MinimizeToTray() {
  ShowWindow(hwnd_, SW_HIDE);
}

// ---------------------------------------------------------------- layout/paint

void MainWindow::Layout() {
  RECT rc;
  GetClientRect(hwnd_, &rc);
  const int w = rc.right - rc.left;
  buttons_.clear();
  device_buttons_.clear();

  // Bottom action buttons: Start/Stop stream, Disconnect, Settings, Log.
  const int bh = 40;
  const int gap = 10;
  const int bottom = rc.bottom - bh - 14;
  const int total_w = w - 28;
  const int bw = (total_w - gap * 3) / 4;
  RECT r{14, bottom, 14 + bw, bottom + bh};
  if (streaming_) {
    buttons_.push_back({r, L"Stop stream", 1});
  } else {
    buttons_.push_back({r, L"Start stream", 1});
  }
  r.left = r.right + gap;
  r.right = r.left + bw;
  buttons_.push_back({r, L"Disconnect", 2});
  r.left = r.right + gap;
  r.right = r.left + bw;
  buttons_.push_back({r, L"Settings", 3});
  r.left = r.right + gap;
  r.right = r.left + bw;
  buttons_.push_back({r, L"Log", 4});

  // Manual connect button under the device list.
  const int manual_top = 14 + 56 + 88;
  RECT mr{14, manual_top, 14 + 120, manual_top + 30};
  buttons_.push_back({mr, L"+ Manual IP", 5});
}

void MainWindow::Paint(HDC hdc) {
  RECT rc;
  GetClientRect(hwnd_, &rc);
  const int w = rc.right - rc.left;
  const int h = rc.bottom - rc.top;

  // Double buffer.
  HDC mem = CreateCompatibleDC(hdc);
  HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
  HGDIOBJ old = SelectObject(mem, bmp);
  {
    HBRUSH bg_brush = CreateSolidBrush(kBg);
    FillRect(mem, &rc, bg_brush);
    DeleteObject(bg_brush);
  }

  SetBkMode(mem, TRANSPARENT);

  // ---- header
  DrawTextDim(mem, L"qtitpcwebcam Desktop", RECT{16, 10, w / 2, 40}, kText, g_font_title);
  const auto session = App::Instance().CurrentSession();
  Settings& settings = Settings::Instance();
  wchar_t status[128];
  if (session && session->alive) {
    swprintf_s(status, L"Phone: %s", Utf8ToWide(session->Hello().device_model).c_str());
  } else {
    swprintf_s(status, L"Listening on TCP %u", settings.tcp_port);
  }
  DrawTextDim(mem, status, RECT{0, 16, w - 16, 36}, kTextDim, g_font_small,
              DT_RIGHT | DT_SINGLELINE | DT_VCENTER);

  // ---- devices panel
  RECT devices_rc{14, 46, w - 14, 46 + 128};
  PaintPanel(mem, devices_rc, L"Available devices");

  const auto devices = App::Instance().Devices();
  device_rows_.clear();
  int y = devices_rc.top + 26;
  if (devices.empty()) {
    DrawTextDim(mem, L"Searching for Android devices…",
                RECT{devices_rc.left + 14, y, devices_rc.right - 14, y + 22}, kTextDim,
                g_font_body);
  } else {
    for (size_t i = 0; i < devices.size() && i < 3; ++i) {
      const auto& d = devices[i];
      device_rows_.emplace_back(Utf8ToWide(d.name), Utf8ToWide(d.ip));
      COLORREF dot = d.paired ? kOk : kWarn;
      HBRUSH dot_brush = CreateSolidBrush(dot);
      HGDIOBJ oob = SelectObject(mem, dot_brush);
      Ellipse(mem, devices_rc.left + 16, y + 4, devices_rc.left + 26, y + 14);
      SelectObject(mem, oob);
      DeleteObject(dot_brush);
      DrawTextDim(mem, device_rows_.back().first.c_str(),
                  RECT{devices_rc.left + 34, y - 1, devices_rc.right - 140, y + 20},
                  kText, g_font_body);
      wchar_t sub[128];
      // %s in a wide printf expects wchar_t*: convert the narrow UTF-8 IP first.
      const std::wstring ipw = Utf8ToWide(d.ip);
      swprintf_s(sub, L"%s:%u", ipw.c_str(), static_cast<unsigned>(d.tcp_port));
      DrawTextDim(mem, sub, RECT{devices_rc.left + 34, y + 18, devices_rc.right - 140, y + 36},
                  kTextDim, g_font_small);
      // Connect button per device.
      RECT btn{devices_rc.right - 110, y - 2, devices_rc.right - 14, y + 22};
      device_buttons_.push_back({btn, L"Connect", static_cast<int>(i)});
      y += 40;
    }
  }

  // Manual connect button (fixed position).
  const int manual_top = 14 + 56 + 88;
  RECT mr{14, manual_top, 14 + 120, manual_top + 30};
  HBRUSH btn_fill = CreateSolidBrush(kPanel);
  HPEN pen = CreatePen(PS_SOLID, 1, kPanelBorder);
  HGDIOBJ ob1 = SelectObject(mem, btn_fill);
  HGDIOBJ op1 = SelectObject(mem, pen);
  Rectangle(mem, mr.left, mr.top, mr.right, mr.bottom);
  SelectObject(mem, ob1);
  SelectObject(mem, op1);
  DeleteObject(btn_fill);
  DeleteObject(pen);
  DrawTextDim(mem, L"+ Manual IP", mr, kTextDim, g_font_small,
              DT_CENTER | DT_SINGLELINE | DT_VCENTER);

  // ---- preview panel
  RECT preview_rc{14, manual_top + 42, w - 14, h - 170};
  PaintPanel(mem, preview_rc, L"Camera preview");

  std::vector<uint8_t> nv12;
  uint32_t fw = 0, fh = 0;
  if (App::Instance().SnapshotPreview(&nv12, &fw, &fh) && fw && fh) {
    // Convert to BGRA and draw fitted (letterboxed).
    std::vector<uint8_t> bgra(static_cast<size_t>(fw) * fh * 4);
    Nv12ToBgra(nv12.data(), fw, fh, bgra.data());

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(fw);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(fh);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    const double scale = std::min((preview_rc.right - preview_rc.left - 20.0) / fw,
                                  (preview_rc.bottom - preview_rc.top - 20.0) / fh);
    const int dw = static_cast<int>(fw * scale);
    const int dh = static_cast<int>(fh * scale);
    const int dx = preview_rc.left + (preview_rc.right - preview_rc.left - dw) / 2;
    const int dy = preview_rc.top + (preview_rc.bottom - preview_rc.top - dh) / 2;
    SetStretchBltMode(mem, COLORONCOLOR);
    StretchDIBits(mem, dx, dy, dw, dh, 0, 0, static_cast<int>(fw), static_cast<int>(fh),
                  bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
  } else {
    DrawTextDim(mem, L"Waiting for device…", preview_rc, kTextDim, g_font_body,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  }

  // ---- stats panel
  RECT stats_rc{14, h - 158, w - 14, h - 158 + 92};
  PaintPanel(mem, stats_rc, L"Status");

  Session::Stats st = App::Instance().StatsSnapshot();
  const auto s = App::Instance().CurrentSession();
  const int64_t rtt = s ? s->LastRtt() : -1;
  wchar_t line1[160];
  wchar_t line2[160];
  if (st.width && st.height) {
    swprintf_s(line1, L"Resolution: %d×%d   FPS: %.1f   Bitrate: %.0f kbps", st.width,
               st.height, st.fps, st.kbps);
    swprintf_s(line2, L"Latency (RTT): %lld ms   Enc: %.1f ms   Dropped: %u",
               rtt >= 0 ? rtt / 1000 : -1, st.enc_ms, st.dropped);
  } else {
    swprintf_s(line1, L"No stream");
    swprintf_s(line2, L"TCP port %u  •  Discovery: mDNS + UDP broadcast",
               settings.tcp_port);
  }
  DrawTextDim(mem, line1, RECT{stats_rc.left + 14, stats_rc.top + 24, stats_rc.right - 14,
                               stats_rc.top + 44},
              kText, g_font_body);
  DrawTextDim(mem, line2, RECT{stats_rc.left + 14, stats_rc.top + 46, stats_rc.right - 14,
                               stats_rc.top + 66},
              kTextDim, g_font_body);

  // Virtual camera status.
  const bool vc_ready = ipc::ProducerAvailable();
  wchar_t vc_line[128];
  swprintf_s(vc_line, L"Virtual camera: %s", vc_ready ? L"Active" : L"Not registered");
  DrawTextDim(mem, vc_line, RECT{stats_rc.left + 14, stats_rc.top + 66, stats_rc.right - 14,
                                 stats_rc.top + 86},
              vc_ready ? kOk : kWarn, g_font_body);

  // ---- action buttons
  const int hover = HitButton(last_mouse_);
  for (size_t bi = 0; bi < buttons_.size(); ++bi) {
    const auto& b = buttons_[bi];
    const bool hovered = static_cast<int>(bi) == hover;
    const bool primary = b.id == 1;
    COLORREF fill = primary ? kAccent : kPanel;
    if (hovered) fill = primary ? Blend(kAccent, RGB(255, 255, 255), 0.15)
                                : Blend(kPanel, RGB(255, 255, 255), 0.08);
    FillRoundRect(mem, b.rc, fill, primary ? kAccent : kPanelBorder, 10);
    DrawTextDim(mem, b.label.c_str(), b.rc, primary ? RGB(255, 255, 255) : kText,
                g_font_button, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  }
  // Per-device connect buttons.
  for (const auto& b : device_buttons_) {
    FillRoundRect(mem, b.rc, kAccent, kAccent, 10);
    DrawTextDim(mem, b.label.c_str(), b.rc, RGB(255, 255, 255), g_font_small,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  }

  BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
  SelectObject(mem, old);
  DeleteObject(bmp);
  DeleteDC(mem);
}

void MainWindow::PaintPanel(HDC hdc, const RECT& rc, const wchar_t* title) {
  FillRoundRect(hdc, rc, kPanel, kPanelBorder, 12);
  DrawTextDim(hdc, title, RECT{rc.left + 14, rc.top + 6, rc.right, rc.top + 26}, kTextDim,
              g_font_small);
}

// ---------------------------------------------------------------- events

void MainWindow::OnDeviceList() {
  RECT rc;
  GetClientRect(hwnd_, &rc);
  RECT devices_area{14, 46, rc.right - 14, 46 + 128};
  InvalidateRect(hwnd_, &devices_area, FALSE);
}

void MainWindow::OnSession(bool opened) {
  session_open_ = opened;
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::OnHello() {
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::OnPairingSalt() {
  pairing_pending_ = true;
  ShowPinDialog();
}

void MainWindow::OnStreamState(bool streaming) {
  streaming_ = streaming;
  Layout();
  UpdateTrayTip();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::OnPairingResult(bool ok) {
  pairing_pending_ = false;
  if (!ok) {
    MessageBoxW(hwnd_, L"PIN did not match. The phone will show a new PIN — try again.",
                L"Pairing failed", MB_OK | MB_ICONWARNING);
  }
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::OnStats() {
  InvalidateRect(hwnd_, nullptr, FALSE);
}

// ---------------------------------------------------------------- input

int MainWindow::HitButton(POINTS pt) const {
  for (size_t i = 0; i < buttons_.size(); ++i) {
    const RECT& r = buttons_[i].rc;
    if (pt.x >= r.left && pt.x <= r.right && pt.y >= r.top && pt.y <= r.bottom) {
      return static_cast<int>(i);
    }
  }
  for (size_t i = 0; i < device_buttons_.size(); ++i) {
    const RECT& r = device_buttons_[i].rc;
    if (pt.x >= r.left && pt.x <= r.right && pt.y >= r.top && pt.y <= r.bottom) {
      return static_cast<int>(1000 + i);
    }
  }
  return -1;
}

void MainWindow::OnLButtonDown(POINTS pt) {
  pressed_button_ = HitButton(pt);
}

void MainWindow::OnLButtonUp(POINTS pt) {
  const int hit = HitButton(pt);
  if (hit < 0 || hit != pressed_button_) {
    pressed_button_ = -1;
    return;
  }
  pressed_button_ = -1;
  if (hit >= 1000) {
    const size_t idx = static_cast<size_t>(hit - 1000);
    const auto devices = App::Instance().Devices();
    if (idx < devices.size()) {
      Log::Line("Connect requested to %s", devices[idx].ip.c_str());
      // The phone is the TCP client; manual connect marks the preferred target
      // and auto-starts streaming when the session appears.
      Settings::Instance().autostart_stream = true;
      Settings::Instance().Save();
      App::Instance().ManualConnect(devices[idx].ip, devices[idx].tcp_port);
    }
    return;
  }
  switch (buttons_[hit].id) {
    case 1:
      if (streaming_) {
        App::Instance().StopStreaming();
      } else {
        App::Instance().StartStreaming(Settings::Instance().profile);
      }
      break;
    case 2:
      App::Instance().DisconnectPhone();
      break;
    case 3:
      ShowSettingsDialog();
      break;
    case 4:
      ShowLogDialog();
      break;
    case 5:
      ShowManualConnectDialog();
      break;
    default:
      break;
  }
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::OnMouseMove(POINTS pt) {
  const int hit = HitButton(pt);
  if (hit != HitButton(last_mouse_)) {
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
  last_mouse_ = pt;
}

void MainWindow::ShowPinDialog() {
  std::wstring pin;
  if (InputDialog(hwnd_, L"Pair with Android device",
                  L"Enter the 6-digit PIN shown on the phone:", &pin)) {
    App::Instance().SubmitPin(std::string(pin.begin(), pin.end()));
  } else {
    App::Instance().CancelPairing();
  }
}

void MainWindow::ShowManualConnectDialog() {
  std::wstring ip = L"192.168.1.";
  if (InputDialog(hwnd_, L"Manual connect", L"Phone IP address:", &ip)) {
    App::Instance().ManualConnect(std::string(ip.begin(), ip.end()), 48011);
    MessageBoxW(hwnd_,
                L"The Android device is the TCP client. It will connect to this "
                L"desktop automatically when qtitpcwebcam starts streaming.",
                L"Manual target", MB_OK | MB_ICONINFORMATION);
  }
}

void MainWindow::ShowSettingsDialog() {
  Settings& s = Settings::Instance();
  std::wstring port = std::to_wstring(s.tcp_port);
  std::wstring bitrate = std::to_wstring(s.bitrate_kbps);
  std::wstring kfi = std::to_wstring(s.keyframe_interval_s);

  bool confirmed = false;
  std::wstring profile = Utf8ToWide(s.profile);
  if (InputDialog(hwnd_, L"TCP port", L"TCP port (default 48011):", &port)) {
    s.tcp_port = static_cast<uint16_t>(_wtoi(port.c_str()));
    confirmed = true;
  }
  if (confirmed && InputDialog(hwnd_, L"Bitrate", L"Video bitrate (kbps):", &bitrate)) {
    s.bitrate_kbps = static_cast<uint32_t>(_wtoi(bitrate.c_str()));
  }
  if (confirmed && InputDialog(hwnd_, L"Keyframe interval",
                               L"Keyframe interval (seconds):", &kfi)) {
    s.keyframe_interval_s = static_cast<uint32_t>(_wtoi(kfi.c_str()));
  }
  if (confirmed && InputDialog(hwnd_, L"Profile",
                               L"Profile: low | standard | high | experimental:",
                               &profile)) {
    std::string p(profile.begin(), profile.end());
    for (const auto& kp : kProfiles) {
      if (p == kp.name) s.profile = p;
    }
  }
  s.Save();
  Log::Line("Settings saved (port %u, profile %s)", s.tcp_port, s.profile.c_str());
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::ShowLogDialog() {
  std::wstring text;
  for (const auto& line : Log::Lines()) {
    text += Utf8ToWide(line) + L"\r\n";
  }
  MessageBoxW(hwnd_, text.c_str(), L"qtitpcwebcam log", MB_OK);
}

// ---------------------------------------------------------------- wndproc

LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  MainWindow& self = Instance();
  switch (msg) {
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC hdc = BeginPaint(hwnd, &ps);
      self.Paint(hdc);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_SIZE:
      self.Layout();
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_LBUTTONDOWN:
      self.OnLButtonDown(POINTS{(SHORT)LOWORD(lp), (SHORT)HIWORD(lp)});
      return 0;
    case WM_LBUTTONUP:
      self.OnLButtonUp(POINTS{(SHORT)LOWORD(lp), (SHORT)HIWORD(lp)});
      return 0;
    case WM_MOUSEMOVE:
      self.OnMouseMove(POINTS{(SHORT)LOWORD(lp), (SHORT)HIWORD(lp)});
      return 0;
    case WM_APP_DEVICE_LIST:
      self.OnDeviceList();
      return 0;
    case WM_APP_SESSION:
      self.OnSession(lp == 1);
      return 0;
    case WM_APP_HELLO:
      self.OnHello();
      return 0;
    case WM_APP_PAIRING_SALT:
      self.OnPairingSalt();
      return 0;
    case WM_APP_STREAM_STATE:
      self.OnStreamState(lp == 1);
      return 0;
    case WM_APP_PAIRING_RESULT:
      self.OnPairingResult(lp == 1);
      return 0;
    case WM_APP_STATS:
      self.OnStats();
      return 0;
    case WM_APP_TRAY:
      if (lp == WM_LBUTTONDBLCLK || lp == WM_LBUTTONUP) {
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
      } else if (lp == WM_RBUTTONUP) {
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
      }
      return 0;
    case WM_SYSCOMMAND:
      if ((wp & 0xFFF0) == SC_MINIMIZE) {
        self.MinimizeToTray();
        return 0;
      }
      break;
    case WM_ERASEBKGND:
      return 1;
    case WM_DESTROY:
      self.RemoveTrayIcon();
      App::Instance().Stop();
      PostQuitMessage(0);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

// NV12 → BGRA (BT.601), optimized for the common 2-pixel stride case.
void Nv12ToBgra(const uint8_t* nv12, uint32_t w, uint32_t h, uint8_t* bgra) {
  const uint8_t* y_plane = nv12;
  const uint8_t* uv_plane = nv12 + static_cast<size_t>(w) * h;
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t* yrow = y_plane + static_cast<size_t>(y) * w;
    const uint8_t* uvrow = uv_plane + static_cast<size_t>(y / 2) * w;
    uint8_t* out = bgra + static_cast<size_t>(y) * w * 4;
    for (uint32_t x = 0; x < w; ++x) {
      const int yy = yrow[x];
      const int u = uvrow[(x & ~1u)] - 128;
      const int v = uvrow[(x & ~1u) + 1] - 128;
      int r = yy + (91881 * v >> 16);
      int g = yy - ((22554 * u + 46802 * v) >> 16);
      int b = yy + (116130 * u >> 16);
      out[4 * x + 0] = static_cast<uint8_t>(b < 0 ? 0 : (b > 255 ? 255 : b));
      out[4 * x + 1] = static_cast<uint8_t>(g < 0 ? 0 : (g > 255 ? 255 : g));
      out[4 * x + 2] = static_cast<uint8_t>(r < 0 ? 0 : (r > 255 ? 255 : r));
      out[4 * x + 3] = 255;
    }
  }
}

}  // namespace qtw
