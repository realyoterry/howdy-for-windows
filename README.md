# WinHowdy

Fast, lightweight, native C++ RGB face unlock for **Windows 10** and **Windows 11**, inspired by Linux [Howdy](https://github.com/boltgolt/howdy).

Uses your **default Windows RGB webcam** (no IR camera required) to automatically recognize your face on both the **Lock Screen** (`Win + L`) and the **Sign-In Screen** (including after a full restart).

[![Build & Package (Windows)](../../actions/workflows/build.yml/badge.svg)](../../actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

## Compatibility

- **Operating System**: Windows 10 (64-bit, 1809+) and Windows 11 (64-bit)
- **Camera**: Any Windows Media Foundation RGB webcam (built-in laptop webcam or USB webcam)
- **Runtime Dependencies**: None — built with static CRT (`/MT`) and ships with `onnxruntime.dll` and ONNX models

## Features

- **Lock Screen & Sign-In Screen (after restart)**: Native Windows Credential Provider V2 COM DLL (`WinHowdyCP.dll`) loaded on demand by `LogonUI.exe`.
- **Ultra-Fast & Low Memory**: Native C++ + Media Foundation + ONNX Runtime CPU (`YuNet` 230 KB detector + `SFace` 37 MB recognizer). No Python, Electron, or background daemon — **0 MB idle RAM** while unlocked.
- **Built-In Dark-Mode Manager UI (`WinHowdyUI.exe`)**:
  - Live mirrored camera preview with bounding box, 5 facial landmarks, match score, latency, and lighting readout
  - Guided **5-pose face enrollment** (Center, Left, Right, Up, Down) with live progress & hints
  - Multiple profile support (e.g., *Default*, *Glasses*, *Dim Room*)
  - Encrypted Windows password vault using **DPAPI (`LocalMachine` scope)**
  - Configurable threshold, timeout, confirmation frames, anti-spoof motion check, low-light threshold, camera picker, and diagnostic logging
  - One-click **Install / Uninstall** buttons and **Lock PC Now** test button
- **Safe Fallback**: Standard Windows Password and PIN tiles are never modified. You can click **Cancel / Use PIN** or switch to **Sign-in options** anytime.

## Quick Install (Single EXE Installer)

1. Download **`WinHowdy-Setup-x64.exe`** from the [Releases](../../releases) page.
2. Run **`WinHowdy-Setup-x64.exe`** and approve the Administrator prompt. It automatically:
   - Installs WinHowdy to `Program Files\WinHowdy`
   - Registers `WinHowdyCP.dll` for Lock Screen & Sign-In Screen (after restart)
   - Adds a Start Menu shortcut and Windows **Apps & Features** uninstall entry
3. Launch **WinHowdy** from the Start Menu:
   - **Enroll Face**: Capture your 5-pose face profile.
   - **Sign-In Vault**: Enter your Windows password and click **Save Encrypted Password**.
   - **Settings** *(optional)*: Tune match threshold (`0.42–0.48` recommended for everyday use).
4. Press **`Win + L`** to test!

## Build From Source

Requirements:
- Windows 10/11 (64-bit)
- Visual Studio 2019, 2022, or 2026 Build Tools with **Desktop development with C++**
- CMake 3.20+

```powershell
# Downloads ONNX Runtime, nlohmann/json, YuNet, and SFace automatically,
# detects your installed Visual Studio version, and compiles Release x64.
powershell -ExecutionPolicy Bypass -File .\scripts\Build.ps1

# Install & register WinHowdyCP.dll (run as Administrator)
powershell -ExecutionPolicy Bypass -File .\scripts\Install.ps1
```

## Uninstall

Right-click **WinHowdy** in the Start Menu and click **Uninstall** (or remove **WinHowdy RGB Face Unlock** from **Settings → Apps → Installed apps**). The uninstaller removes the Credential Provider registration and asks whether to delete your enrolled face profiles and encrypted password vault.

If you installed from source, you can also run in an Administrator PowerShell:

```powershell
# Uninstall integration (keeps enrolled profiles & settings)
powershell -ExecutionPolicy Bypass -File .\scripts\Uninstall.ps1

# Uninstall everything including profiles, config, and DPAPI vault
powershell -ExecutionPolicy Bypass -File .\scripts\Uninstall.ps1 -RemoveUserData
```

## Diagnostics CLI

```powershell
WinHowdyCLI.exe --status
WinHowdyCLI.exe --list-cameras
WinHowdyCLI.exe --test-engine
WinHowdyCLI.exe --test-camera
```

## Security Note

RGB webcams do **not** provide infrared depth/3D liveness hardware like Windows Hello IR cameras. WinHowdy includes multi-frame confirmation and optional motion-delta checks to reduce trivial spoofing, and protects stored credentials with Windows DPAPI + strict ACLs. Please read [SECURITY.md](SECURITY.md) before using WinHowdy on a shared or high-security device.

## Third-Party Components

- [ONNX Runtime](https://github.com/microsoft/onnxruntime) — MIT License
- [YuNet Face Detection](https://github.com/opencv/opencv_zoo/tree/main/models/face_detection_yunet) — MIT License
- [SFace Face Recognition](https://github.com/opencv/opencv_zoo/tree/main/models/face_recognition_sface) — Apache 2.0 License
- [nlohmann/json](https://github.com/nlohmann/json) — MIT License

## License

[MIT](LICENSE)
