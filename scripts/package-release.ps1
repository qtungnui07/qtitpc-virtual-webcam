# qtitpcwebcam - release packaging script.
# Collects build artifacts into artifacts\ as described in aim.md §11:
#   NovaCam artifacts renamed for the qtitpcwebcam project:
#   - qtitpcwebcam-Android.apk
#   - qtitpcwebcam-Windows-Setup.exe   (requires Inno Setup; skipped if absent)
#   - qtitpcwebcam-Source.zip
# Usage: powershell -ExecutionPolicy Bypass -File scripts\package-release.ps1
param()

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$outDir = Join-Path $repoRoot "artifacts"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

# Android APK.
$apk = Join-Path $repoRoot "android\app\build\outputs\apk\debug\app-debug.apk"
if (Test-Path $apk) {
  Copy-Item $apk (Join-Path $outDir "qtitpcwebcam-Android.apk") -Force
  Write-Host "packaged: qtitpcwebcam-Android.apk"
} else {
  Write-Warning "APK not built - run scripts\build-android.ps1 first"
}

# Windows binaries.
$exe = Join-Path $repoRoot "build\windows\windows\desktop\qtitpcwebcam-desktop.exe"
$dll = Join-Path $repoRoot "build\windows\windows\virtual-camera\directshow\qtitpcwebcam-vc-dshow.dll"
$mf = Join-Path $repoRoot "build\windows\windows\virtual-camera\media-foundation\qtitpcwebcam-mfcam.exe"
if ((Test-Path $exe) -and (Test-Path $dll)) {
  Write-Host "packaged: windows binaries (see installer for the Setup.exe)"
} else {
  Write-Warning "Windows binaries not built - run scripts\build-windows.ps1 first"
}

# Installer via Inno Setup (when available).
$iscc = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
$iss = Join-Path $repoRoot "windows\installer\qtitpcwebcam.iss"
if (Test-Path $iscc) {
  & $iscc $iss
  $setup = Join-Path $outDir "qtitpcwebcam-Windows-Setup.exe"
  if (Test-Path $setup) { Write-Host "packaged: qtitpcwebcam-Windows-Setup.exe" }
} else {
  Write-Warning "Inno Setup 6 not installed - build the installer with ISCC.exe windows\installer\qtitpcwebcam.iss"
}

# Source archive (git-tracked files only, no build output).
$zip = Join-Path $outDir "qtitpcwebcam-Source.zip"
$stamp = Get-Date -Format "yyyyMMdd"
if (Test-Path $zip) { Remove-Item $zip -Force }
cmd /c "git -C `"$repoRoot`" archive --format=zip --output=`"$zip`" HEAD 2>nul" | Out-Null
if (-not (Test-Path $zip) -or (Get-Item $zip).Length -eq 0) {
  # No commits yet: stage the tree excluding ignored dirs, then zip.
  $tmp = Join-Path $env:TEMP "qtw-source-$stamp"
  if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force }
  New-Item -ItemType Directory -Force -Path $tmp | Out-Null
  # robocopy exit codes < 8 mean success; hide them from PowerShell.
  cmd /c "robocopy `"$repoRoot`" `"$tmp`" /E /XD _downloads build artifacts .git android\.gradle /XF *.log /NFL /NDL /NJH /NJS /NP" | Out-Null
  if ($LASTEXITCODE -ge 8) { Write-Warning "robocopy failed ($LASTEXITCODE)" }
  Compress-Archive -Path (Join-Path $tmp "*") -DestinationPath $zip -Force
  Remove-Item $tmp -Recurse -Force
}
Write-Host "packaged: qtitpcwebcam-Source.zip"

Write-Host ""
Write-Host "Artifacts in $outDir :"
Get-ChildItem $outDir | ForEach-Object { Write-Host ("  " + $_.Name + "  (" + [math]::Round($_.Length / 1KB) + " KB)") }
