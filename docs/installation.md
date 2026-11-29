# Installation & Uninstallation

## Windows

### Installer (recommended)

1. Run `qtitpcwebcam-Windows-Setup.exe` (built by
   `scripts/package-release.ps1` or the CI `windows` workflow).
2. Approve the admin prompt: registering the DirectShow camera device
   (`IFilterMapper2` device category) needs HKLM writes. Nothing else on the
   system is modified — **no kernel driver, no test mode, no signature
   enforcement changes**.
3. Firewall: on first launch Windows asks to allow `qtitpcwebcam-desktop.exe`
   on private networks — allow it (the desktop listens on TCP 48011 for the
   phone).

Files installed to `%ProgramFiles%\qtitpcwebcam`:
- `qtitpcwebcam-desktop.exe`
- `qtitpcwebcam-vc-dshow.dll` (registered by the installer via `regserver`)
- `qtitpcwebcam-mfcam.exe` (Windows 11 22H2+ MF camera provider)

Settings live in `%APPDATA%\qtitpcwebcam\settings.json` (trusted-phone session
keys are DPAPI-encrypted inside it). Uninstalling removes the program files
and unregisters the camera; delete `%APPDATA%\qtitpcwebcam` manually if you
also want to drop pairing records.

### Manual install

```
# elevated
copy qtitpcwebcam-vc-dshow.dll C:\Tools\qtitpcwebcam\
regsvr32 C:\Tools\qtitpcwebcam\qtitpcwebcam-vc-dshow.dll
qtitpcwebcam-desktop.exe
```

Uninstall: `regsvr32 /u <dll>` and delete the files. The MF virtual camera
registers for the lifetime of the provider process only — closing
`qtitpcwebcam-mfcam.exe` (or the desktop) removes it.

## Android

1. `adb install -r qtitpcwebcam-Android.apk` (or open the APK on the phone;
   allow installing from that source).
2. Open **qtitpcwebcam** — grant **Camera**; on Android 13+ also allow
   notifications (the streaming notification).
3. Keep the phone on the same Wi-Fi as the PC.

## Wi-Fi connection quick check

- Desktop shows "Listening on TCP 48011".
- Phone shows its IP on the main screen.
- If discovery does not list the phone within ~10 s: APs with client
  isolation block mDNS/broadcast — enter the phone IP manually in the
  desktop and press **+ Manual IP**, then **Connect** (the phone connects
  back to the desktop automatically).
