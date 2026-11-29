# qtitpcwebcam — Architecture

## Components

```
+--------------------------------------------------------------+
| Android app (Kotlin, no external deps)                        |
|  MainActivity ── starts ──► CameraStreamingService (fg, camera)|
|  CameraController (Camera2) → VideoEncoder (MediaCodec H.264)  |
|  StreamTransport (TCP client)  + DiscoveryResponder (UDP/NSD)  |
|  PairingManager (PIN, AndroidKeyStore) + Protocol (framing)    |
+--------------------------------------------------------------+
                        │ TCP 48011 (framed, AES-256-GCM after pairing)
                        ▼
+--------------------------------------------------------------+
| qtitpcwebcam Desktop (C++17, Win32)                           |
|  NetServer (accept/session threads) → Decoder (MF H.264 MFT)  |
|  DecodeThread → FrameProducer ─┐                              |
|  MainWindow (custom dark UI)   │                              |
+--------------------------------┼------------------------------+
                                 │ shared memory (4-slot seqlock)
                                 │ + frame/shutdown events
              +------------------+------------------+
              ▼                                     ▼
  qtitpcwebcam-vc-dshow.dll              qtitpcwebcam-mfcam.exe
  DirectShow source filter               MF virtual camera (Win11 22H2+)
  (FrameConsumer inside each process)    (FrameConsumer)
```

## Threads (desktop)

| Thread | Role |
|---|---|
| UI thread | Win32 message loop, custom painting, dialogs |
| accept thread | TCP listener on port 48011 |
| session threads | per-connection framing read loop, dispatch, pings |
| decode thread | consumes video packets, feeds MF decoder, publishes NV12 to the FrameProducer and the preview buffer |
| ticker thread | 1 s cadence: rate computation, ping (clock sync), UI stats refresh |

The decoder/virtual-camera pipeline never depends on the GUI render loop:
when the window is minimized or the preview is hidden, decoding and frame
publication continue.

## Shared frame buffer IPC (`windows/virtual-camera/common`)

- Named file mapping `qtitpcwebcam_vc_shm` (Local\ session namespace)
- Header (magic/version/dims/format/slot geometry) + 4 slots of
  `[SlotHeader + NV12 bytes]`
- Producer publishes round-robin with a per-slot sequence number; consumers
  snapshot the newest READY slot (seqlock: copy + verify, no global lock)
- Named events: `qtitpcwebcam_vc_frame_event` (auto-reset, new frame),
  `qtitpcwebcam_vc_shutdown_event` (producer exiting)
- Resolution changes rebuild the mapping; consumers re-attach on mismatch

## DirectShow filter (no Base Classes library)

`qtitpcwebcam-vc-dshow.dll` implements from scratch:

- `IBaseFilter` + `IAMFilterMiscFlags` (aggregation-capable COM)
- Output pin: `IPin`, `IAMStreamConfig` (6 caps: {480p,720p,1080p} × {NV12,YUY2}),
  `IKsPropertySet` (pin category = PIN_CATEGORY_CAPTURE, required by the
  Capture Graph Builder), `IMediaSeeking` (stub)
- Worker thread (activated in Pause): pulls the newest frame from the shared
  buffer, converts NV12→YUY2 when negotiated, delivers with reference-clock
  timestamps; renders the GDI-generated placeholder frame when the producer
  is absent (uses the frame rate of the negotiated format)
- Registration: `DllRegisterServer` writes the CLSID and calls
  `IFilterMapper2::RegisterFilter` into `CLSID_VideoInputDeviceCategory`,
  which generates the device-moniker Instance key and the `FilterData` blob
  automatically. Plain COM DLL — no kernel driver, no test signing.

## MF virtual camera (Windows 11 22H2+)

`qtitpcwebcam-mfcam.exe` implements a complete `IMFMediaSource` + stream
(`MENewStream`/`MEMediaSample` event flow, request tokens via
`MFSampleExtension_Token`) over the same shared buffer and registers the
camera with `MFCreateVirtualCamera` (software camera source, session
lifetime, current-user access). It stays alive while the desktop runs.

## Crypto (all via OS primitives)

| Purpose | Windows | Android |
|---|---|---|
| PBKDF2-HMAC-SHA256 (100k) | BCrypt | `PBKDF2WithHmacSHA256` |
| HKDF-SHA256 | BCrypt HMAC (manual expand) | `HmacSHA256` (manual expand) |
| AES-256-GCM | BCrypt `BCryptDecrypt` | `AES/GCM/NoPadding` |
| Secret storage | DPAPI (user scope) | AndroidKeyStore wrap |
| CRC-32 | table impl (IEEE) | `java.util.zip.CRC32` |

Both sides implement **exactly** the derivation chain in
`protocol/pairing.md` §3; `tests/windows` pins the PBKDF2/HMAC vectors.

## Latency measurement (honest numbers)

- `ping`/`pong` every 1–2 s gives NTP-style clock offset + RTT
- displayed latency = (desktop receive time − phone capture timestamp)
  − clock offset; fps/kbps are computed from actual delivered bytes
- the phone reports `stats` (encoder fps, drop count, battery) every 2 s
