# Compatibility

Two camera implementations ship, because Windows apps enumerate cameras
through different stacks:

| Implementation | Seen by | Windows version |
|---|---|---|
| DirectShow source filter (`qtitpcwebcam-vc-dshow.dll`) | apps that enumerate `CLSID_VideoInputDeviceCategory`: Chrome/Chromium, Firefox, Zoom, Discord, OBS (*Video Capture Device*), Teams (DS path), most webcam tools | Windows 10 & 11 |
| Media Foundation virtual camera (`qtitpcwebcam-mfcam.exe`) | Media Foundation apps (e.g. the Windows **Camera** app) | Windows 11 22H2+ only |

### Verified on the development machine (Windows 10 21H2, x64)

| Check | Result |
|---|---|
| Unit tests (JSON/CRC/crypto/PBKDF2/HMAC vectors/AES-GCM/framing/IPC) | **PASS** |
| Device enumeration sees `qtitpcwebcam Virtual Camera` | **PASS** (regsvr32 + ICreateDevEnum test) |
| Live DirectShow graph streams through the camera | **PASS** — 44 frames / 1.5 s ≈ 29.3 fps @ 720p NV12 |
| Desktop app starts, listens TCP 48011, MF decoder configured | **PASS** (smoke run + log) |
| Android APK builds (no external deps) | **PASS** (866 KB debug APK) |
| Real phone end-to-end (Nova 2i) | **not yet run** — see tests/integration/MANUAL-CHECKLIST.md |
| Media Foundation virtual camera at runtime | **compiles, not testable here** (needs Windows 11 22H2+) |
| Installer (`qtitpcwebcam.iss`) | scripted; builds where Inno Setup 6 is available (CI) |

### App compatibility notes

- **OBS Studio**: add *Video Capture Device* → `qtitpcwebcam Virtual Camera`.
  OBS is a DirectShow app — works on Win10/11. OBS is **not required** for
  qtitpcwebcam to function.
- **Chrome/Meet**: uses DirectShow enumeration — works (also verify camera
  permission in the browser).
- **Discord/Vesktop**: DirectShow — works (the filter was loaded by
  Chromium-based clients during development, confirming enumeration).
- **Zoom**: DirectShow — works; pick the camera in video settings.
- **Windows Camera app**: needs the MF camera → Windows 11 22H2+ with
  `qtitpcwebcam-mfcam.exe` running.

### Formats

- DirectShow output pins: **NV12** and **YUY2**, 640×480@30, 1280×720@30,
  1920×1080@30 (IAMStreamConfig caps). The internal path is NV12; YUY2 is
  converted in the filter.
- MF camera: NV12 1280×720@30 (v1; follows the negotiated stream size on
  re-attach).
- Wire: H.264 Annex-B, AES-256-GCM encrypted after pairing.
