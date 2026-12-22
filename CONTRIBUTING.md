# Contributing to WinHowdy

Thank you for helping improve WinHowdy!

## Development Setup

1. Install **Visual Studio 2019, 2022, or 2026 Build Tools** with the **Desktop development with C++** workload and Windows 10/11 SDK.
2. Install **CMake 3.20+**.
3. Run:
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\Build.ps1
   ```
   This automatically downloads `onnxruntime`, `nlohmann/json`, `yunet.onnx`, and `sface.onnx` (all gitignored).

## Verifying Changes

Before opening a pull request:
1. Ensure `scripts\Build.ps1` completes with zero errors and zero new warnings.
2. Run diagnostics:
   ```powershell
   .\build\Release\WinHowdyCLI.exe --status
   .\build\Release\WinHowdyCLI.exe --test-engine
   .\build\Release\WinHowdyCLI.exe --list-cameras
   ```
3. If you modified `src/cp/` (Credential Provider):
   - Test both **Lock Screen** (`Win + L`) and **Cancel / Use PIN** fallback.
   - Never block `LogonUI.exe` threads with synchronous waits or thread joins.
   - Always test `scripts\Uninstall.ps1` leaves normal Password/PIN login intact.
4. Keep code UTF-8 encoded (CMake enables `/utf-8` on MSVC).

## Coding Style

- C++17, standard Windows SDK APIs, minimal external dependencies.
- Keep idle memory at 0 MB (no always-running background services).
- Never commit `vault.dat`, `profiles.json`, `config.json`, logs, or hardcoded user paths.
