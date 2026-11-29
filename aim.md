# PROJECT: NovaCam — Turn Android Phones into Native Windows Webcams Over Wi-Fi

## 1. ROLE & OBJECTIVE

You are a Senior Software Engineer specializing in:

- Android development (Kotlin, Java, Camera2 API)
- Windows native development (C++, Win32, COM)
- DirectShow and Media Foundation
- Real-time video streaming
- Video encoding and decoding (H.264, MJPEG, FFmpeg)
- Network programming (TCP, UDP, WebRTC)
- Desktop application development
- Windows installers and driver deployment
- Performance optimization for low-end Android devices

Your task is to **design, implement, build, test, and document a complete open-source application called NovaCam**.

NovaCam transforms an Android smartphone into a native Windows webcam over a local Wi-Fi network.

The final product must work without OBS Studio, OBS Virtual Camera, Window Capture, Game Capture, or third-party virtual webcam applications.

The Windows application must provide its own native virtual camera named:

**NovaCam Virtual Camera**

Target platforms:

- Android 7.0 and newer, where supported by the required camera APIs
- Huawei Nova 2i as the primary test device
- Windows 10 64-bit
- Windows 11 64-bit

The project must be suitable for publishing as an open-source GitHub repository.

Do not stop after generating architecture documentation. Implement actual source code, build configurations, installer scripts, and tests.

Do not claim that a feature works unless it has been built and tested.

---

## 2. PRODUCT REQUIREMENTS

### 2.1 Android Application

Application name: NovaCam

Package name: `dev.novacam.mobile`

Programming language: Kotlin

Minimum Android SDK: 24

Target SDK: latest stable version supported by the development environment.

Primary device:

Huawei Nova 2i, potentially running Android 7 or Android 8 with EMUI.

Required capabilities:

1. Capture video using the rear camera.
2. Switch between rear and front cameras.
3. Stream video to Windows through local Wi-Fi.
4. Operate without displaying the camera preview.
5. Provide a black-screen mode.
6. Reduce screen brightness to the lowest supported level.
7. Prevent accidental touches within the application.
8. Keep the camera active during an established session when Android permits.
9. Display connection status.
10. Display device IP address.
11. Show video resolution and FPS.
12. Allow the user to stop streaming.
13. Automatically reconnect after temporary Wi-Fi disconnections.
14. Release camera and encoder resources correctly when streaming ends.
15. Handle Android permissions and lifecycle events safely.

### 2.2 Black Screen Mode

Implement a feature named:

**Stealth Screen**

When enabled:

- Hide the camera preview.
- Display a completely black application interface.
- Set the activity window brightness to its minimum supported value.
- Hide navigation and status bars where Android permits.
- Ignore ordinary touch gestures on the black-screen interface.
- Keep video capture and streaming active.
- Provide a clearly documented way to exit the mode.
- Keep Android's system camera privacy indicators and notifications intact.

Suggested exit mechanism:

Long-press the screen for three seconds to reveal a confirmation control.

Do not interfere with the power button, emergency controls, system security features, or Android privacy indicators.

Do not require root access.

### 2.3 Background Camera Streaming

Investigate Android background camera limitations.

Use a foreground service where supported and permitted.

Requirements:

- Start streaming only after an explicit user action.
- Show an appropriate ongoing notification.
- Use the correct foreground service type and permissions for the Android version.
- Avoid starting camera capture from an unauthorized background state.
- Handle activity minimization.
- Handle screen locking gracefully.
- Detect camera interruption and report it to the Windows receiver.

Important:

Do not assume that turning off the physical display allows continuous camera capture on all Android versions.

If the Huawei Nova 2i stops camera capture when the display is physically off, use the black-screen activity as the supported fallback.

Never bypass Android security or privacy restrictions.

---

## 3. CAMERA CAPTURE ENGINE

Use Android Camera2 API as the primary implementation.

Architecture:

```text
Camera2 API
    |
    v
Capture Session
    |
    v
MediaCodec Encoder
    |
    v
H.264 Frames
    |
    v
Network Transport
    |
    v
Windows Receiver
```

Do not create a visible camera preview surface.

Use an encoder input Surface directly where supported.

Camera capabilities must be queried dynamically.

Support these configurable profiles:

| Profile | Resolution | FPS |
|---|---|---|
| Low | 640×480 | 15/30 |
| Standard | 1280×720 | 30 |
| High | 1920×1080 | 30 |
| Experimental | 1920×1080 | 60 |

Only expose profiles actually supported by the device's camera and encoder.

Default profile:

1280×720 at 30 FPS, falling back to 640×480 if unsupported or unstable.

Encoder:

- H.264/AVC
- Hardware acceleration when available
- Configurable bitrate
- Configurable keyframe interval
- Low-latency settings where supported

Suggested initial bitrate:

- 480p: 1–2 Mbps
- 720p: 2–4 Mbps
- 1080p: 4–8 Mbps

Implement safe fallback when hardware encoding is unavailable.

Do not assume that all MediaCodec encoders support the same parameters.

---

## 4. NETWORK STREAMING

NovaCam must operate over a local Wi-Fi network.

Internet access must not be required for ordinary LAN streaming.

Architecture:

```text
Android Device
      |
      | Wi-Fi
      |
Local Router / Hotspot
      |
      v
Windows Receiver
```

### 4.1 Device Discovery

Implement automatic discovery using:

- Android NSD
- mDNS / DNS-SD
- A compatible Windows discovery implementation

Service name:

`_novacam._tcp.local`

The Windows application must automatically discover available Android devices.

Also provide manual IP connection as a fallback.

### 4.2 Pairing

Support:

- Automatic device discovery
- Pairing code
- QR code pairing
- Manual IP connection
- Remembered trusted devices
- Explicit disconnect

Require user confirmation before the first connection.

Do not automatically trust arbitrary devices on the LAN.

### 4.3 Streaming Protocol

Prefer H.264 over a low-latency transport.

Evaluate WebRTC, RTP/UDP, and TCP-based transport.

Choose a protocol based on implementation complexity, latency, security, and compatibility with older Android devices.

For the production implementation, prioritize:

- Encrypted communication
- Low latency
- Frame sequence numbers
- Timestamps
- Packet loss handling
- Reconnection
- Jitter buffering
- Adaptive bitrate where practical

Do not send raw H.264 packets without defining framing, timestamps, codec configuration, and packet boundaries.

Keep control messages separate from video data.

Document the wire protocol.

---

## 5. WINDOWS RECEIVER

Application name:

**NovaCam Desktop**

Target systems:

- Windows 10 x64
- Windows 11 x64

Preferred implementation:

- C++17 or newer for native video and virtual camera components
- Qt 6 for desktop GUI, if compatible with the supported Windows versions
- CMake for native builds

Python may be used for development tools and automated tests, but the final Windows application should not require users to install Python.

### 5.1 Windows UI

Create a modern desktop interface.

Visual style:

- Dark theme
- Minimal layout
- Rounded panels
- Blue accent color
- Clear connection status
- Compact device controls

Main screen:

```text
+-------------------------------------------+
| NovaCam Desktop                  Settings  |
+-------------------------------------------+
|                                           |
|  Available Devices                        |
|                                           |
|  Huawei Nova 2i                           |
|  Wi-Fi • Available                        |
|                                           |
|  [ Connect ]                              |
|                                           |
+-------------------------------------------+
|                                           |
|  Camera Preview                           |
|                                           |
|  [ Live video from Android ]              |
|                                           |
+-------------------------------------------+
|                                           |
|  Resolution: 1280×720                     |
|  FPS: 30                                  |
|  Bitrate: 3 Mbps                          |
|  Latency: 45 ms                           |
|                                           |
|  Virtual Camera: Active                   |
|                                           |
|  [ Disconnect ]  [ Settings ]             |
+-------------------------------------------+
```

All performance metrics must be measured rather than fabricated.

### 5.2 Receiver Features

Implement:

- Device discovery
- Pairing
- Connection management
- H.264 decoding
- Video rendering
- Virtual camera frame delivery
- Resolution switching
- FPS control
- Bitrate control
- Front/rear camera switching
- Connection statistics
- Automatic reconnection
- Error reporting
- Log viewer
- Minimize to system tray
- Start with Windows (optional)

The receiver must work even when its own video preview is hidden.

Video decoding and virtual camera output must not depend on the GUI render loop.

---

## 6. NATIVE WINDOWS VIRTUAL CAMERA

This is a critical requirement.

NovaCam must provide its own virtual webcam implementation.

Camera display name:

**NovaCam Virtual Camera**

Do not use:

- OBS Virtual Camera
- Unity Capture
- pyvirtualcam as the final implementation
- Window Capture
- Game Capture
- Screen Capture

The final implementation must be owned by the NovaCam project.

### 6.1 Windows 10 Support

Investigate and implement a DirectShow virtual camera source filter using C++ and COM.

Requirements:

- Register as a video capture device.
- Appear in compatible webcam selection menus.
- Expose standard video formats.
- Deliver frames received by NovaCam Desktop.
- Support frame timestamps.
- Support clean start and stop.
- Handle receiver disconnections.
- Avoid crashes when multiple applications query camera capabilities.

Implement an appropriate IPC mechanism between NovaCam Desktop and the DirectShow filter.

Preferred IPC:

- Named shared memory for frame buffers
- Named events for synchronization
- Shared metadata for width, height, pixel format, timestamp, and frame sequence

Design the IPC to avoid excessive memory copying.

Support at least:

- 640×480 at 30 FPS
- 1280×720 at 30 FPS

Use standard formats such as NV12 or YUY2 where appropriate.

### 6.2 Windows 11 Support

Investigate the Media Foundation Virtual Camera APIs available on supported Windows 11 builds.

Implement a Media Foundation camera provider where practical.

The implementation must:

- Register a virtual camera using supported Windows APIs.
- Expose the NovaCam video stream.
- Support standard camera consumers.
- Handle lifecycle events.
- Handle permissions and registration failures.
- Avoid relying on undocumented Windows internals.

### 6.3 Compatibility Strategy

Use a shared frame provider architecture:

```text
NovaCam Receiver
       |
       v
Frame Provider
       |
       v
Shared Memory / IPC
       |
       +------------------------+
       |                        |
       v                        v
DirectShow Camera       Media Foundation Camera
       |                        |
       v                        v
Windows 10 Apps         Windows 11 Apps
```

Do not assume DirectShow and Media Foundation virtual cameras behave identically.

Prevent duplicate or confusing camera registrations where possible.

Document which applications recognize each implementation.

### 6.4 Virtual Camera Behavior

When NovaCam is connected:

Show the live Android camera stream.

When NovaCam is disconnected:

Display a generated placeholder frame containing:

`NovaCam — Waiting for device`

When NovaCam reconnects:

Resume video automatically.

When resolution changes:

Renegotiate media types safely or convert frames to the currently negotiated output format.

Do not expose uninitialized memory as video frames.

### 6.5 Installation

Provide a proper installer.

The installer must:

- Install NovaCam Desktop.
- Install required virtual camera components.
- Register the camera using supported mechanisms.
- Request administrator privileges only when necessary.
- Support uninstall.
- Remove registered components during uninstall.
- Clean up application-owned files.
- Avoid changing unrelated system settings.

Do not disable Windows driver signature enforcement.

Do not require Windows Test Mode for ordinary use.

If a particular camera implementation requires driver signing or another deployment prerequisite, document it rather than bypassing it.

---

## 7. PERFORMANCE OPTIMIZATION

The Huawei Nova 2i is an older device.

Optimize for:

- Low CPU usage
- Low memory usage
- Low battery consumption
- Low device temperature
- Stable streaming
- Minimal frame drops
- Low network latency

### 7.1 Android Optimization

Use:

- Hardware H.264 encoding
- Direct encoder input Surface
- Minimal buffer copies
- No camera preview rendering
- Efficient network buffering
- Dedicated capture and networking threads
- Controlled queue sizes

Avoid:

- Bitmap conversion per frame
- Unnecessary JPEG encoding
- Large frame queues
- Busy-wait loops
- Repeated buffer allocations

### 7.2 Windows Optimization

Use:

- Hardware decoding where available
- Efficient frame conversion
- Shared memory IPC
- Bounded queues
- Frame dropping when the consumer is slower
- Separate networking, decoding, and UI threads

Ensure the Windows GUI remains responsive during connection loss or video decoding failures.

### 7.3 Performance Targets

These are engineering goals, not guaranteed results:

| Metric | Target |
|---|---|
| Resolution | 720p |
| Frame rate | 30 FPS |
| LAN latency | Under 100 ms |
| Reconnection | Under 5 seconds |
| Video codec | H.264 |
| Initial bitrate | 3 Mbps |

Measure actual performance and report results.

---

## 8. SECURITY

NovaCam must be designed for legitimate, user-authorized webcam streaming.

Requirements:

- Explicit camera permission
- Explicit connection approval
- Visible connection state
- Android camera privacy indicators preserved
- Pairing authentication
- Encrypted streaming
- Trusted-device management
- Disconnect controls
- No hidden remote camera activation
- No unauthorized background camera startup

Bind network services to appropriate interfaces.

Avoid exposing unauthenticated camera streaming endpoints to the internet.

Do not log pairing secrets or sensitive video content.

---

## 9. REPOSITORY STRUCTURE

Create the following repository:

```text
NovaCam/
|
+-- android/
|   +-- app/
|   |   +-- src/main/
|   |   |   +-- java/dev/novacam/mobile/
|   |   |   |   +-- MainActivity.kt
|   |   |   |   +-- camera/
|   |   |   |   |   +-- CameraController.kt
|   |   |   |   |   +-- VideoEncoder.kt
|   |   |   |   +-- network/
|   |   |   |   |   +-- DiscoveryService.kt
|   |   |   |   |   +-- StreamTransport.kt
|   |   |   |   |   +-- PairingManager.kt
|   |   |   |   +-- service/
|   |   |   |   |   +-- CameraStreamingService.kt
|   |   |   |   +-- ui/
|   |   |   |       +-- HomeScreen.kt
|   |   |   |       +-- BlackScreenActivity.kt
|   |   |   +-- AndroidManifest.xml
|   |   +-- build.gradle.kts
|   +-- settings.gradle.kts
|
+-- windows/
|   +-- desktop/
|   |   +-- src/
|   |   |   +-- main.cpp
|   |   |   +-- MainWindow.cpp
|   |   |   +-- DeviceDiscovery.cpp
|   |   |   +-- StreamReceiver.cpp
|   |   |   +-- VideoDecoder.cpp
|   |   |   +-- FrameProvider.cpp
|   |   +-- include/
|   |   +-- CMakeLists.txt
|   |
|   +-- virtual-camera/
|   |   +-- common/
|   |   |   +-- SharedFrameBuffer.h
|   |   |   +-- SharedFrameBuffer.cpp
|   |   +-- directshow/
|   |   |   +-- NovaCamFilter.cpp
|   |   |   +-- NovaCamStream.cpp
|   |   |   +-- Registration.cpp
|   |   |   +-- CMakeLists.txt
|   |   +-- media-foundation/
|   |       +-- NovaCamMediaSource.cpp
|   |       +-- NovaCamVirtualCamera.cpp
|   |       +-- CMakeLists.txt
|   |
|   +-- installer/
|       +-- NovaCam.iss
|
+-- protocol/
|   +-- messages.md
|   +-- pairing.md
|   +-- streaming.md
|
+-- tests/
|   +-- android/
|   +-- windows/
|   +-- integration/
|
+-- scripts/
|   +-- build-android.ps1
|   +-- build-windows.ps1
|   +-- package-release.ps1
|
+-- docs/
|   +-- architecture.md
|   +-- installation.md
|   +-- troubleshooting.md
|   +-- compatibility.md
|
+-- .github/
|   +-- workflows/
|       +-- android.yml
|       +-- windows.yml
|
+-- .gitignore
+-- LICENSE
+-- README.md
```

You may improve this structure when necessary, but maintain clear separation between Android, Windows Receiver, and virtual camera implementations.

---

## 10. IMPLEMENTATION ROADMAP

### Phase 1 — Android Camera Engine

Implement:

- Android project
- Camera2 capture
- Hardware H.264 encoder
- No-preview capture
- Black-screen mode
- Basic streaming service
- Camera switching
- Resolution selection

Deliverable:

An installable APK that can stream encoded camera frames.

### Phase 2 — Windows Receiver

Implement:

- Native desktop application
- Network connection
- H.264 decoding
- Video preview
- Connection status
- Basic settings
- Frame provider interface

Deliverable:

Windows application that displays the Android video stream.

### Phase 3 — Virtual Camera

Implement:

- Shared frame buffer
- DirectShow source filter
- Camera registration
- Virtual camera frame output
- Windows 10 compatibility tests
- Windows 11 compatibility tests

Deliverable:

A webcam device called NovaCam Virtual Camera that compatible applications can select directly.

### Phase 4 — Windows 11 Media Foundation

Implement:

- Media Foundation virtual camera integration
- Registration and lifecycle handling
- Compatibility testing
- Installer integration

Deliverable:

Native Windows 11 virtual camera support where the required APIs are available.

### Phase 5 — Production Features

Implement:

- Automatic LAN discovery
- Pairing authentication
- Encrypted streaming
- Reconnection
- Performance metrics
- Error handling
- Logging
- Installer
- Uninstaller
- GitHub Actions CI/CD

---

## 11. BUILD & RELEASE REQUIREMENTS

Android:

- Build with Gradle.
- Generate a debug APK.
- Provide release signing instructions.
- Do not commit signing keys.

Windows:

- Build with CMake and MSVC.
- Target x64.
- Provide a reproducible build script.
- Package required runtime dependencies.
- Generate an installer using Inno Setup or an equivalent tool.

Expected release artifacts:

```text
NovaCam-Android.apk
NovaCam-Windows-Setup.exe
NovaCam-Source.zip
```

Only produce these artifacts after successful builds.

Do not fabricate compiled binaries.

---

## 12. TESTING REQUIREMENTS

Test the following scenarios:

1. Android and Windows on the same Wi-Fi.
2. Manual IP connection.
3. Automatic device discovery.
4. Successful pairing.
5. Camera streaming without preview.
6. Black-screen mode.
7. Camera switching.
8. Resolution switching.
9. Wi-Fi disconnection.
10. Automatic reconnection.
11. Android app backgrounding.
12. Physical screen locking.
13. Windows Receiver minimized.
14. Virtual camera selected in Discord.
15. Virtual camera selected in Google Meet.
16. Virtual camera selected in Zoom.
17. Virtual camera selected in OBS as a Video Capture Device.
18. Receiver disconnected while a camera consumer remains open.
19. Windows 10 installation and uninstallation.
20. Windows 11 installation and uninstallation.

For tests requiring physical hardware or third-party applications, provide a manual test checklist if the environment cannot execute them.

Report actual test results separately from untested assumptions.

---

## 13. README REQUIREMENTS

Create a professional GitHub README containing:

- Project overview
- Feature list
- Architecture diagram
- Screenshots section
- System requirements
- Android installation
- Windows installation
- Wi-Fi connection instructions
- Virtual camera setup
- Build instructions
- Troubleshooting
- Known limitations
- Compatibility matrix
- Development roadmap
- Contributing guidelines
- License information

Explain clearly that the application does not require OBS.

---

## 14. CODING STANDARDS

Follow these rules:

1. Write real, functional source code.
2. Do not use pseudocode in production files.
3. Do not leave critical functions unimplemented.
4. Use modular architecture.
5. Handle errors explicitly.
6. Avoid unnecessary dependencies.
7. Prefer stable, documented APIs.
8. Maintain Android 7/8 compatibility where possible.
9. Use thread-safe synchronization.
10. Prevent memory leaks and camera resource leaks.
11. Validate network inputs.
12. Document platform-specific limitations.
13. Provide build commands.
14. Provide automated tests where possible.
15. Never report an untested feature as completed.

If a feature cannot be implemented reliably, explain the blocker and provide a working fallback.

---

## 15. EXECUTION INSTRUCTIONS FOR THE CODING AGENT

You must actively implement the project in the current workspace.

Follow this workflow:

**Step 1:** Inspect the development environment and available build tools.

**Step 2:** Create the complete repository structure.

**Step 3:** Implement the Android camera capture and encoder.

**Step 4:** Implement the network transport and protocol.

**Step 5:** Implement the Windows receiver.

**Step 6:** Implement the shared frame provider.

**Step 7:** Implement the native DirectShow virtual camera.

**Step 8:** Implement Windows 11 Media Foundation support where feasible.

**Step 9:** Implement the desktop GUI and Android UI.

**Step 10:** Implement installers and build scripts.

**Step 11:** Add tests and documentation.

**Step 12:** Run available builds and tests.

**Step 13:** Fix compilation errors and test failures.

**Step 14:** Report the implementation status and remaining blockers.

Do not stop after writing a project plan.

Do not substitute OBS or another third-party webcam driver for NovaCam's own virtual camera implementation.

If the environment lacks the Android SDK, Windows SDK, MSVC, or physical devices, implement the code that can be written, validate what is possible, and clearly identify the remaining verification steps.

Work incrementally and preserve buildable milestones.

Prioritize a functioning end-to-end MVP over advanced features.

## FINAL ACCEPTANCE CRITERIA

The project is considered complete only when:

- Android captures video without displaying a preview.
- Android streams video over Wi-Fi.
- Windows receives and decodes the video.
- NovaCam provides its own virtual camera.
- Compatible Windows applications can select NovaCam Virtual Camera.
- OBS is not required.
- Black-screen mode works.
- Both Windows 10 and Windows 11 have documented, tested installation paths.
- The repository includes reproducible build instructions.
- Build and test results are reported accurately.

**Start implementing NovaCam now. Create the repository and begin with the Android Camera2 capture engine, network protocol, and Windows receiver. Continue through the remaining phases without waiting for approval unless a genuine external dependency or user decision blocks progress.**