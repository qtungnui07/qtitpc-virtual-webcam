# qtitpcwebcam

**Turn an Android phone into a native Windows webcam over Wi-Fi — no OBS required.**

qtitpcwebcam streams your phone's rear/front camera (H.264, hardware encoded,
no preview shown) to a Windows desktop app, decodes it, and feeds it into a
**self-owned virtual camera** — `qtitpcwebcam Virtual Camera` — that any
Windows app (Zoom, Discord, Meet, OBS as *Video Capture Device*, Chrome…)
can select directly.

```
Android phone (Camera2 → MediaCodec H.264)
        │  Wi-Fi LAN (TCP 48011, AES-GCM encrypted)
        ▼
qtitpcwebcam Desktop  ──decode──► preview + stats
        │  shared memory IPC
        ├─► qtitpcwebcam Virtual Camera (DirectShow)  ──► Windows 10 apps
        └─► qtitpcwebcam Virtual Camera (Media Foundation) ──► Windows 11 apps
```

> **OBS is not needed.** No OBS Virtual Camera, no window capture, no
> third-party webcam driver: the virtual camera implementation in
> `windows/virtual-camera/` is owned by this project.

## Features

- **Android app** (Kotlin, no external dependencies, ~0.9 MB APK)
  - Camera2 capture directly into the hardware H.264 encoder (zero preview)
    on Android 5.0+; Camera1 + buffer-fed encoder fallback on Android 4.4
    (Camera2 does not exist there)
  - Profiles: 480p@30, 720p@30, 1080p@30, 1080p@60 (only supported ones offered)
  - **Stealth Screen**: black interface, minimum brightness, immersive mode,
    touches ignored — exit via 3-second long-press (nothing hidden, no root,
    Android privacy indicators untouched)
  - Foreground service (`camera` type), reconnects automatically, survives
    temporary Wi-Fi drops
  - Pairing: 6-digit PIN + on-screen approval; trusted devices remembered
    (keys wrapped by AndroidKeyStore)
  - Discovery: mDNS (NSD) + UDP broadcast; manual IP always available
- **Windows desktop** (C++17, Win32 — no runtime dependencies to install)
  - H.264 decode via the built-in Media Foundation decoder
  - Dark custom-drawn UI with live preview and measured stats
    (fps / bitrate / RTT-based latency — never fabricated)
  - Discovery, PIN pairing (PBKDF2→HKDF→AES-256-GCM encrypted sessions),
    trusted devices (DPAPI-protected)
  - System-tray friendly, publishes frames through shared memory
- **Virtual camera** (C++ COM, self-registered — no kernel driver)
  - DirectShow source filter: NV12 + YUY2, IAMStreamConfig, pin categories,
    placeholder frames ("qtitpcwebcam — Waiting for device") when idle
  - Media Foundation virtual camera for Windows 11 22H2+ (`MFCreateVirtualCamera`)
- **Verified on this machine**: unit tests (protocol, crypto vectors, framing,
  shared-buffer IPC) **pass**, and a live DirectShow graph test **streams
  720p30 NV12** through the virtual camera.

## Repository layout

```
android/          Kotlin app (Camera2, MediaCodec, TCP, pairing, service, UI)
windows/
  desktop/        C++ receiver (networking, decoder, GUI, frame provider)
  virtual-camera/
    common/       shared-frame-buffer IPC (shared memory + events)
    directshow/   DirectShow source filter (self-registered COM DLL)
    media-foundation/  MF virtual camera provider (Windows 11)
  installer/      Inno Setup script
protocol/         wire protocol specs (streaming, messages, pairing)
tests/windows/    unit + integration tests (crypto, framing, IPC, live graph)
scripts/          build-windows.ps1, build-android.ps1, package-release.ps1
docs/             architecture, installation, troubleshooting, compatibility
```

## System requirements

| Component | Requirement |
|---|---|
| Phone | Android 4.4+ (KitKat) — Camera2 path on 5.0+, Camera1 fallback on 4.4; primary test target: Huawei Nova 2i |
| PC | Windows 10 x64 (DirectShow camera) / Windows 11 22H2+ (MF camera) |
| Network | Same Wi-Fi/LAN, **no Internet needed** |
| PC build | VS 2022/2026 C++ workload, CMake+Ninja (see `scripts/build-windows.ps1`) |
| Phone build | Android SDK 34, JDK 17+ (`scripts/build-android.ps1`) |

## Installation

### Windows

1. Build or download the release (`artifacts/qtitpcwebcam-Windows-Setup.exe`).
2. Run the installer (admin approval is needed once — it registers the
   DirectShow camera device; no test mode, no signature changes).
3. Launch **qtitpcwebcam Desktop**. Allow it through Windows Firewall for
   private networks when prompted (it listens on TCP 48011).

Manual install alternative:

```
regsvr32 qtitpcwebcam-vc-dshow.dll      (run as Administrator)
qtitpcwebcam-desktop.exe
```

### Android

1. Install `qtitpcwebcam-Android.apk` (`adb install -r` or sideload).
2. Grant Camera (and notification) permissions.
3. Connect the phone to the **same Wi-Fi** as the PC.

## Using it

1. Start **qtitpcwebcam Desktop** — the phone appears in "Available devices"
   (mDNS/broadcast), or add its IP manually.
2. Press **Connect**. The phone shows an approval box with a 6-digit PIN —
   approve it and type the PIN on the desktop.
3. Streaming starts automatically (or press **Start stream** on either side).
4. Select **"qtitpcwebcam Virtual Camera"** in Zoom/Discord/Meet/OBS.
5. Optional: press **Stealth Screen** on the phone to turn its screen black
   (long-press 3 s to exit).

## Build from source

```
powershell -ExecutionPolicy Bypass -File scripts\build-windows.ps1 -Test
powershell -ExecutionPolicy Bypass -File scripts\build-android.ps1
powershell -ExecutionPolicy Bypass -File scripts\package-release.ps1
```

## Documentation

- [docs/architecture.md](docs/architecture.md) — components, threads, IPC
- [protocol/streaming.md](protocol/streaming.md) — wire format, encryption, reconnection
- [protocol/pairing.md](protocol/pairing.md) — discovery + pairing flows
- [docs/installation.md](docs/installation.md) — detailed install/uninstall
- [docs/troubleshooting.md](docs/troubleshooting.md) — common problems
- [docs/compatibility.md](docs/compatibility.md) — which apps see which camera
- [tests/integration/MANUAL-CHECKLIST.md](tests/integration/MANUAL-CHECKLIST.md) —
  the 20 manual scenarios from the spec

## Known limitations

See [docs/compatibility.md](docs/compatibility.md) — notably: the DirectShow
camera is visible to DirectShow-enumerating apps (Chrome, Zoom, OBS, Discord…);
Media Foundation-only apps (e.g. the Windows Camera app) need Windows 11 22H2+
and the MF provider. The MF virtual camera implementation compiles but is
**untested on real Windows 11 hardware** at the time of writing (this repo's
test machine runs Windows 10).

## Contributing & License

MIT — see [LICENSE](LICENSE). PRs welcome; please keep the wire protocol docs
in `protocol/` in sync with both implementations.
