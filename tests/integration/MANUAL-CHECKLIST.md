# Manual Test Checklist (hardware / third-party apps)

Automated coverage lives in `tests/windows` (protocol, crypto, framing,
shared-memory IPC, device enumeration, live DirectShow graph). The scenarios
below need physical devices or third-party apps and must be verified by hand.
Record results in the "Result" column; do **not** mark anything done without
actually running it.

| # | Scenario | Steps | Expected | Result |
|---|---|---|---|---|
| 1 | Phone & PC on same Wi-Fi | Connect both to one AP | Phone discovered on desktop | ☐ |
| 2 | Manual IP connection | `+ Manual IP` → phone IP → Connect | Session pairs | ☐ |
| 3 | Automatic discovery | Start desktop, open phone app | Phone listed via mDNS/broadcast | ☐ |
| 4 | Pairing | Approve on phone, type PIN on desktop | `pairing_ok`, encrypted mode starts | ☐ |
| 5 | Streaming without preview | Start stream; keep phone in pocket | Frames on desktop preview, phone screen unused | ☐ |
| 6 | Black-screen mode | Press Stealth Screen; long-press 3 s | Screen black, brightness min, streaming continues; 3-s hold reveals exit | ☐ |
| 7 | Camera switching | Switch front/back during stream | New stream_started, frames flip | ☐ |
| 8 | Resolution switching | Change profile, restart stream | New caps negotiated, no crash | ☐ |
| 9 | Wi-Fi drop | Toggle phone Wi-Fi 5 s | State reconnecting; recovers | ☐ |
| 10 | Auto reconnection | Restore Wi-Fi | Paired session resumes < 5 s | ☐ |
| 11 | App backgrounding | Home button during stream | Streaming continues (foreground service) | ☐ |
| 12 | Screen lock | Lock phone during stream | If capture stops: camera_interrupted reported; Stealth Screen is the supported mode | ☐ |
| 13 | Desktop minimized | Minimize during stream | Stats continue; decode keeps running | ☐ |
| 14 | OBS Video Capture Device | Add source → select qtitpcwebcam Virtual Camera | Live image (not placeholder) | ☐ |
| 15 | Google Meet (Chrome) | Camera picker → qtitpcwebcam Virtual Camera | Live image | ☐ |
| 16 | Discord | Settings → Video → camera | Live image | ☐ |
| 17 | Zoom | Video settings → camera | Live image | ☐ |
| 18 | Receiver closed while camera open | Close desktop during OBS session | Placeholder "Waiting for device"; resumes on reconnect | ☐ |
| 19 | Win10 install/uninstall | Run Setup.exe, then uninstall | Camera registered → removed; files cleaned | ☐ |
| 20 | Win11 install/uninstall | Same on Windows 11 22H2+ | Same + MF camera present while provider runs | ☐ |

## Environment

- [ ] Test phone: ______________________ (Android ____; Huawei Nova 2i target)
- [ ] Test PC: Windows ________ build ________
- [ ] qtitpcwebcam version: ____________
