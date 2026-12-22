# Changelog

All notable changes to WinHowdy are documented in this file.

## [1.0.0] - 2026-12-23

### Added
- Native C++ Windows Credential Provider V2 (`WinHowdyCP.dll`) supporting both Lock Screen (`Win + L`) and Sign-In Screen after restart.
- Native dark-mode Win32 Manager UI (`WinHowdyUI.exe`) with:
  - Live mirrored webcam preview, bounding box, 5 landmarks, match score, and latency readout
  - Guided 5-pose face enrollment with live progress bar and hints
  - Multi-profile management
  - DPAPI-encrypted Windows password vault (`LocalMachine` scope)
  - Full settings UI (threshold, timeout, confirmation frames, anti-spoof motion mode, camera selector, brightness threshold, logging)
  - One-click elevated Install / Uninstall buttons
- Headless diagnostics CLI (`WinHowdyCLI.exe`).
- Portable `scripts/DownloadDeps.ps1`, `scripts/Build.ps1`, `scripts/Install.ps1`, and `scripts/Uninstall.ps1` supporting Windows 10 (64-bit) and Windows 11 (64-bit) with Visual Studio 2019/2022/2026 auto-detection.
- GitHub Actions workflow (`.github/workflows/build.yml`) to build, test, and package `WinHowdy-win-x64.zip`.

### Fixed
- Read YuNet detector input shape dynamically (`640×640`) instead of assuming `320×320`.
- Enabled `/utf-8` compilation on MSVC to prevent garbled symbols in title bar and UI strings.
- Added `WS_CLIPCHILDREN`, suppressed `WM_ERASEBKGND`, and scoped repaints to eliminate UI flicker during live preview.
- Made **Cancel / Use PIN** in `WinHowdyCP.dll` non-blocking with proper field visibility and `CredentialsChanged` handoff.
