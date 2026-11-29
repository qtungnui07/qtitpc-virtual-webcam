; qtitpcwebcam — Windows installer (Inno Setup 6).
;
; Installs:
;   - qtitpcwebcam Desktop (receiver app)
;   - qtitpcwebcam-mfcam.exe (Media Foundation virtual camera provider, Win11)
;   - the DirectShow virtual camera DLL, registered via regsvr32
;
; No kernel driver, no test mode, no driver-signature changes: the DirectShow
; filter is a plain self-registered COM DLL (see protocol + docs/architecture).
; Requires admin only for registering the DirectShow camera device.

#define AppName "qtitpcwebcam"
#define AppVersion "1.0.0"
#define AppPublisher "qtitpcwebcam"
#define VcamClsid "{B7A3F2C1-8D94-4E52-9A6B-3C5D7E8F9A01}"

[Setup]
AppId={{8F4C2A56-3B71-4E6D-9C2A-5D8E9F01A2B3}
AppName={#AppName} Desktop
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
UninstallDisplayIcon={app}\qtitpcwebcam-desktop.exe
OutputDir=..\..\artifacts
OutputBaseFilename=qtitpcwebcam-Windows-Setup
Compression=lzma2
SolidCompression=yes
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
WizardStyle=modern

[Files]
Source: "..\..\build\windows\windows\desktop\qtitpcwebcam-desktop.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\build\windows\windows\virtual-camera\directshow\qtitpcwebcam-vc-dshow.dll"; DestDir: "{app}"; Flags: ignoreversion regserver
Source: "..\..\build\windows\windows\virtual-camera\media-foundation\qtitpcwebcam-mfcam.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\README.md"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
Source: "..\..\docs\compatibility.md"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist

[Icons]
Name: "{group}\qtitpcwebcam Desktop"; Filename: "{app}\qtitpcwebcam-desktop.exe"
Name: "{autodesktop}\qtitpcwebcam Desktop"; Filename: "{app}\qtitpcwebcam-desktop.exe"

[Run]
Filename: "{app}\qtitpcwebcam-desktop.exe"; Description: "Launch qtitpcwebcam Desktop"; Flags: nowait postinstall skipifsilent

[UninstallRun]
; Unregister the DirectShow camera on removal (regserver flag handles DLL
; COM keys; this also clears the device-category instance).
Filename: "{sys}\regsvr32.exe"; Parameters: "/u /s ""{app}\qtitpcwebcam-vc-dshow.dll"""; Flags: runhidden; RunOnceId: "UnregVcam"

[UninstallDelete]
; Application-owned files only (settings live in %APPDATA%\qtitpcwebcam).
Type: files; Name: "{app}\*.log"
