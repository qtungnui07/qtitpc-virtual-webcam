# Troubleshooting

## Phone never appears in the desktop device list

1. Same Wi-Fi network? (Hotspot isolation on hotel/AP "guest" networks blocks
   mDNS and broadcast — use manual IP.)
2. Firewall: the desktop must be allowed inbound TCP 48011 on private
   networks.
3. mDNS bind failure is logged at startup if another mDNS stack owns UDP 5353;
   the UDP broadcast fallback on 48100 still works.
4. Manual IP: desktop → **+ Manual IP** → phone IP → the phone connects back
   automatically (it is the TCP client).

## Pairing fails / camera starts but desktop shows placeholder

1. Re-check the 6-digit PIN (it refreshes on every new pairing attempt).
2. If decryption fails (device rotated), press Forget on either side and pair
   again; `pairing_failed` keeps the session alive so you can retry the PIN.
3. The desktop logs to `%APPDATA%\qtitpcwebcam\desktop.log` — look for
   `decrypt failed` / `CRC mismatch`.

## "qtitpcwebcam Virtual Camera" not listed in an app

- See `docs/compatibility.md`: DirectShow-enumerating apps (Chrome, Zoom,
  Discord, OBS Video Capture Device, Firefox…) see the DirectShow camera.
  Media-Foundation-only apps (Windows Camera app) require Windows 11 22H2+
  and the MF provider running.
- Verify registration: `reg query "HKLM\SOFTWARE\Classes\CLSID\{860BB310-5D01-11D0-BD3B-00A0C911CE86}\Instance"` —
  an entry named `qtitpcwebcam Virtual Camera` must exist.
- Or run the integration tests:
  `build\windows\tests\windows\qtitpcwebcam-test-device.exe` (enumeration)
  and `...qtitpcwebcam-test-vcam.exe` (live 720p30 graph).

## Camera stops when the phone screen turns off

Android may stop camera capture with the display off (device-dependent).
qtitpcwebcam therefore ships **Stealth Screen**: the screen stays on at zero
brightness with a black interface. This is the supported fallback on the
Huawei Nova 2i (EMUI stops capture on screen-off).

## High latency or stutter

- 2.4 GHz Wi-Fi is congested — prefer 5 GHz or a USB-tethered AP.
- Lower the profile (720p→480p) in desktop Settings; bitrate is configurable.
- Desktop Settings: lower bitrate, or reduce keyframe interval (bigger
  keyframes = burstier traffic).

## Windows: SetFormat fails / decode fails

The desktop decodes with the built-in MF H.264 decoder (NV12 out). If logs
show `decoder` errors, update Windows Media Feature Pack (N-editions need the
Media Feature Pack).

## Android: encoder rejects a profile

Only profiles the camera **and** encoder both support are offered; if you
force one via the desktop (`start_stream`), the phone answers
`stream_rejected` with the reason. 1080p60 is experimental on most devices.

## AndroidKeyStore unavailable (rare OEM builds) or Android 4.4

Trusted-device keys fall back to a per-install XOR pad (logged at startup);
this is weaker than hardware-backed wrapping — pair only on trusted LANs or
re-pair when you reinstall the app. On Android 4.4-5.1 (API 19-22) this is
the expected path: AndroidKeyStore AES key generation requires API 23+.
