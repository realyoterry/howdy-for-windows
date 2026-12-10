# Contributing

Thanks for helping! This project touches the Windows sign-in path, so the most important rule is:
**never develop or test the Credential Provider on the machine you depend on.**

## 1. Set up

* Visual Studio 2022 (Desktop development with C++, Windows 10/11 SDK) or Build Tools, CMake ≥ 3.21, Git, PowerShell 5.1+.
* `scripts\fetch-ort.ps1`, then `cmake -S . -B build -G "Visual Studio 17 2022" -A x64` and `cmake --build build --config Release`.
* Portable unit tests (also run on Linux CI): `ctest --test-dir build -C Release --output-on-failure`.
  These cover protocol parsing, matching maths, image ops, config and the liveness heuristic - **add tests here for anything portable**.

## 2. Test in a VM - without locking yourself out

1. Create a Windows 10/11 VM (Hyper-V, VMware or VirtualBox). Give it a **local admin account with a password you know** and, ideally, a **second admin account**.
2. Take a **snapshot** ("clean"). Take another before every install of a new provider build.
3. Camera options:
   * VMware / VirtualBox: pass a USB webcam through to the VM.
   * Hyper-V (no webcam passthrough) or no camera at all: build with `-DHOWDY_ENABLE_TEST_SOURCES=ON` and point the service at a video of yourself:
     `howdy_app.exe config set test_source C:\clips\me.mp4`. **That build relaxes security - never install it on a real machine.**
4. Install with `scripts\install.ps1 -BinDir <your build output>`; enroll; press Win+L (or use the hypervisor's "lock"/Ctrl-Alt-Del → Lock).
5. Keep a second session or the hypervisor console open while testing. If the tile misbehaves: sign in with the password, or run `emergency-disable.bat`, or **revert the snapshot**.
6. Stuck at the sign-in screen? Boot into WinRE → Command Prompt → `howdy-emergency-disable.bat` (see README).

Debugging tips:

* Service: `howdy_service.exe --console` (stop the service first) prints nothing but logs to `C:\ProgramData\HowdyForWindows\logs\service.log` and `OutputDebugString` (use DebugView / `dbgview /k` as admin).
* Provider (runs in `LogonUI.exe`): rely on `provider.log` and `OutputDebugString`; attaching a debugger to LogonUI needs a kernel debugger or WinDbg as SYSTEM.
* After rebuilding the provider you may need to lock/unlock once (LogonUI restarts) before the old DLL is released; `install.ps1` renames a locked DLL out of the way.
* Provider code **must not throw** into LogonUI and must stay free of heavy dependencies - keep ML/camera code in the service.

## 3. Coding guidelines

* C++20, MSVC `/W4`, static CRT. No new runtime dependencies without discussion.
* **Secrets** (passwords, decrypted blobs, wire payloads): `SecureWString` / `SecureBytes`, never `std::wstring` (SSO keeps small strings un-wiped). Don't log them.
* Treat all pipe input as hostile: use `proto::Reader` (bounds-checked), cap sizes, never trust lengths.
* Every failure path in the provider must end in "no tile / normal sign-in", never in blocking sign-in.
* Keep the camera closed unless a scan is in progress and the session is locked / at sign-in.
* Update `README.md` / `SECURITY.md` when behaviour or the threat model changes.

## 4. Pull requests

* Fork → branch (`fix/...`, `feat/...`) → PR against `main`; fill in the PR template.
* One logical change per PR; include tests for portable code and describe how you tested the Windows parts (VM, Windows build, camera model).
* CI must pass (Linux portable tests; Windows build, tests, packaging).
* By contributing you agree your work is licensed under the MIT License.

## 5. Releasing (maintainers)

1. Keep the SHA-256 values in `models/models.json` aligned with reviewed upstream model files and licenses. The release CI and installer run `scripts\fetch-models.ps1 -RequirePinned`.
2. Update `CHANGELOG.md` and `src/common/version.h` (`HOWDY_VERSION` and `HOWDY_VERSION_W`), commit, `git tag -a vX.Y.Z -m "..."`, `git push origin main vX.Y.Z`.
3. The `build-release` workflow builds, tests, zips and attaches `howdy-for-windows-<tag>-win-x64.zip` + `.sha256` to the GitHub release.
4. Smoke-test the ZIP in a fresh VM before announcing.

## 6. Reporting security issues

Privately - see [SECURITY.md](SECURITY.md). Everything else: use the issue templates.

Please follow the [Code of Conduct](CODE_OF_CONDUCT.md).
