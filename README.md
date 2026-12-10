# Howdy for Windows

Lightweight, open-source **face unlock for the Windows 10/11 lock screen using an ordinary RGB webcam** (no IR
sensor needed) - in the spirit of [Howdy](https://github.com/boltgolt/howdy) for Linux.

Native C++20, no Python, no OpenCV. Everything runs **locally and offline**: ONNX Runtime for inference, Media
Foundation for the camera, DPAPI for secrets.

## Features

* **Lock-screen tile** ("Looking for you...") that signs you in automatically on a match; PIN / password tiles are never removed.
* **Fast:** YuNet face detection + SFace embeddings (MobileFaceNet-class) via ONNX Runtime; CPU by default,
  optional DirectML build. When lock-screen face unlock is enabled, models are warmed at lock time (camera stays closed),
  so a scan typically needs only a few frames.
* **Passive anti-spoofing** (configurable): MiniFASNet model and/or a landmark micro-movement check. Off / motion / model / both.
* **Idle by default:** the camera opens only while a scan is requested **and** the session is locked or at sign-in.
* **Fail-safe:** covered / unplugged / dark camera, crashed service, missing models, Safe Mode, or a rejected password
  all fall back to normal sign-in. Repeated failures trigger a cool-down; a rejected saved password pauses face unlock for that account
  (so it can't cause an account lockout loop).
* **Small trust surface:** the DLL inside LogonUI contains no ML or camera code - only a pipe client.
* **Settings app** (Start Menu): live preview, enroll, test with live scores, options. Exits completely when closed. Also a **CLI**.
## Architecture

```mermaid
flowchart LR
  subgraph LogonUI["LogonUI.exe (SYSTEM)"]
    CP["howdy_provider.dll<br/>ICredentialProvider<br/>'Face unlock' tile"]
  end
  subgraph SVC["howdy_service.exe (SYSTEM service)"]
    AUTH["Authenticator<br/>detect → liveness → embed → match"]
    STORE["Store<br/>templates + password<br/>DPAPI (machine) + ACL'd files"]
    CAM["Media Foundation<br/>RGB webcam"]
    ONNX["ONNX Runtime<br/>YuNet · SFace · MiniFASNet"]
  end
  APP["howdy_app.exe<br/>(elevated, only while open)<br/>GUI + CLI"]
  CP -- "Auth pipe<br/>DACL: SYSTEM only<br/>client must be LogonUI.exe" --> AUTH
  AUTH --> CAM
  AUTH --> ONNX
  AUTH --> STORE
  APP -- "Admin pipe<br/>DACL: SYSTEM + Administrators" --> STORE
  APP -. "own camera for preview" .-> CAM
  WTS["WTS session notifications<br/>LOCK / UNLOCK"] --> SVC
```

Unlock sequence:

```
Win+L ──► service gets WTS_SESSION_LOCK ──► if lock-screen scans are enabled, warms models (camera stays closed)
LogonUI loads provider ──► provider connects to \\.\pipe\HowdyForWindows.Auth  (service verifies: SYSTEM + LogonUI.exe)
service: session really locked? ──► open camera ──► per frame: brightness · detect · size · liveness · embed · cosine match
match for N consecutive frames + liveness ok ──► service sends domain/user/password (SYSTEM-only pipe) ──► buffers zeroed
provider ──► CredentialsChanged → LogonUI auto-submits KERB_INTERACTIVE_UNLOCK_LOGON via Negotiate
anything else (timeout, covered camera, no service ...) ──► tile shows a message; PIN/password work as usual
```

Components: [`src/provider`](src/provider) (COM DLL) · [`src/service`](src/service) (recognition + store) ·
[`src/app`](src/app) (Win32 GUI + CLI) · [`src/common`](src/common) (protocol, camera, models, config, helpers).

## Security disclaimer (RGB vs IR)

Windows Hello face authentication uses an **infrared camera** with depth/texture sensing. Howdy for Windows uses a
plain **2D RGB** image, so:

* A **printed photo, a photo/video on a phone or tablet screen, or a good replay** can fool the recogniser.
  The anti-spoof model reduces casual attacks; it does **not** make 2D face unlock safe against a motivated attacker.
* Twins/lookalikes, bad lighting and low-quality cameras raise both false-accept and false-reject rates.
* Treat it as **convenience, not strong authentication**. Do not use it on machines holding sensitive data, keep
  `logon_enabled=0` (the default) unless you accept the risk at the sign-in screen, and enable **BitLocker** (stored
  secrets are only as safe as the disk - see [SECURITY.md](SECURITY.md)).

## Requirements

* Windows 10 (1903+) or Windows 11, **x64**. (ARM64: not built or tested.)
* A webcam that Media Foundation can read (built-in or UVC USB).
* Local account, Microsoft account **with a password**, or domain account whose password you can type.
  Windows Hello PINs cannot be replayed by a Credential Provider; if Windows is set to *require Windows Hello sign-in* for
  Microsoft accounts, password sign-in is blocked and this tool cannot help.
* To build: Visual Studio 2022 (Desktop C++ workload, Windows 10/11 SDK), CMake ≥ 3.21, PowerShell 5.1+.

## Build

```powershell
git clone https://github.com/realyoterry/howdy-for-windows
cd howdy-for-windows
.\scripts\fetch-ort.ps1                       # ONNX Runtime (CPU) -> third_party\onnxruntime
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

`fetch-ort.ps1` stages downloads before replacing the package; any previous destination is preserved in a sibling
`.previous.<random-id>` directory.

Outputs land in `build\bin\` (`howdy_provider.dll`, `howdy_service.exe`, `howdy_app.exe`, `onnxruntime*.dll`).
DirectML (experimental): `.\scripts\fetch-ort.ps1 -DirectML` and configure with `-DHOWDY_DIRECTML=ON`, then set `use_directml=1`.
For VM testing without a camera passthrough see [CONTRIBUTING.md](CONTRIBUTING.md) (`-DHOWDY_ENABLE_TEST_SOURCES=ON`, never ship that build).

## Install

**From a release:** unzip, then in an elevated PowerShell:

```powershell
.\scripts\install.ps1             # prompts for confirmation; add -CreateRestorePoint if you like
```

**From a local build:** `.\scripts\install.ps1 -BinDir .\build\bin\Release`

The script copies files to `C:\Program Files\HowdyForWindows`, locks down ACLs, downloads the ONNX models
(`scripts\fetch-models.ps1`), installs and starts the service, checks that it answers, and **only then** registers the
Credential Provider. It also places `howdy-emergency-disable.bat` in the root of your system drive.
Custom `-InstallDir` values must remain under `Program Files`, `Program Files (x86)`, or `ProgramData`.

## Usage

1. Start Menu → **Howdy for Windows** (UAC prompt; the app needs admin rights to talk to the service).
2. Type your Windows password (it is what face unlock signs in with; it is validated with Windows before it is stored).
3. **Enroll my face** - follow the 8 prompts (straight, left, right, up, down...). Good, even light helps a lot.
4. **Test recognition** - the frame turns green when a probe would match.
5. Face unlock is disabled by default. Only if you accept the RGB-camera spoofing risk, check **Use on the lock screen**
   and **Save settings**; then press **Win+L** to try it. Your PIN/password remain available.

CLI (elevated terminal):

```
howdy_app.exe status | list | enroll [--user DOMAIN\name] | update-password | remove | test
howdy_app.exe config list | get KEY | set KEY VALUE
```

If you change your Windows password, run **Update saved password only** (or `update-password`); until then face unlock
pauses itself after one rejected attempt.

### Settings (`C:\ProgramData\HowdyForWindows\config.ini`)

| Key | Default | Meaning |
|---|---|---|
| `threshold` | `0.60` | Minimum cosine similarity needed (higher = stricter). Tune with *Test recognition*. |
| `liveness_mode` | `both` | `off` · `motion` · `model` · `both` |
| `liveness_threshold` | `0.70` | MiniFASNet "real" probability required |
| `motion_min` | `0.004` | Landmark micro-movement required (weak heuristic) |
| `consecutive_frames` | `2` | Agreeing frames required |
| `min_face_px` / `min_luma` | `90` / `28` | Minimum face width / brightness |
| `timeout_ms` | `6000` | Give up and show the normal sign-in |
| `max_failures` / `lockout_seconds` | `3` / `30` | Cool-down after repeated failed scans |
| `unlock_enabled` / `logon_enabled` | `0` / `0` | Offer on the lock screen / at the sign-in screen (both opt-in) |
| `camera_name` | *(first)* | Substring of the camera's name |
| `use_directml` | `0` | Try DirectML (needs the DirectML build) |
| `model_dir` | *(install dir)\models* | Alternative model folder |

Logs: `C:\ProgramData\HowdyForWindows\logs\` (no images, embeddings or passwords are ever logged).
Upgrades preserve existing settings. If an older installation has `unlock_enabled=1`, turn it off unless you explicitly
want to opt in to face unlock. Before opting in, also verify `liveness_mode=both`; older settings (including `off`) are
preserved. These checks reduce risk but do not make RGB face recognition strong authentication.

## Fail-safe behaviour

| Situation | Result |
|---|---|
| Service stopped / pipe missing | Provider returns `E_NOTIMPL` → no tile, normal sign-in |
| Camera covered, dark, unplugged, busy, driver hang | Tile shows a message after the timeout; PIN/password work |
| Models missing / corrupt | Scan fails closed; normal sign-in |
| Safe Mode (`SM_CLEANBOOT`) or `HKLM\SOFTWARE\HowdyForWindows\Disabled=1` | Provider disabled |
| Windows rejects the stored password | Auto-submit stops, user flagged "password out of date" |
| Too many failed scans | Face unlock pauses for `lockout_seconds` |
| Exceptions in provider code | Throwing paths are wrapped (`try/catch`); the goal is that none reaches LogonUI |

## Safe Mode / recovery

Your PIN and password are never removed, so you can normally just sign in with them. To remove Howdy from the lock screen:

* **Normal Windows or Safe Mode** (sign in with your password): open an elevated Command Prompt and run
  `C:\howdy-emergency-disable.bat` (or `scripts\emergency-disable.bat`).
* **Cannot reach Windows:** boot to the Recovery Environment (hold **Shift** while clicking *Restart*, or interrupt boot three times) →
  *Troubleshoot → Advanced options → Command Prompt*, then run the script from a USB stick or the system drive:
  `D:\howdy-emergency-disable.bat` (drive letters differ in WinRE; the script auto-detects Windows, or pass it: `... E:`).
  It edits the **offline** registry: removes the provider registration, sets `Disabled=1`, disables the service. If the drive is
  BitLocker-locked, unlock it first with `manage-bde -unlock C: -RecoveryPassword <key>`.
* Full removal: `.\scripts\uninstall.ps1` (add `-KeepData` to keep templates).

Manual one-liner if you have no script: `reg delete "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\{E9F4D31C-5C94-41BF-8EDB-F64E8FC6EE15}" /f`

## Known limitations

These are the places most likely to need real-hardware debugging - please report what you see:

1. **Camera from Session 0.** The service captures from a SYSTEM service. Whether Windows' camera privacy
   settings or the Frame Server allow this on every device/OS build is unverified. If it fails, the planned fix is a
   helper process launched into the interactive session.
2. **When LogonUI creates providers.** The scan starts when the provider is "advised". Whether that happens as soon as the
   lock screen appears (vs. after a key press) can vary by Windows build.
3. **Generic tile.** The tile is a generic credential (under *Sign-in options*), not merged into the user tile as Windows Hello is.
4. **Cross-thread UI updates** are funnelled through a message-only window on LogonUI's UI thread; unverified inside LogonUI.
5. **Model files:** SHA-256 pins in `models/models.json` are checked for existing and downloaded files. The MiniFASNet ONNX
   is a community conversion whose pre-processing follows the original Silent-Face repository but has not been validated here.
6. **Thresholds** are conservative starting points, not measured FAR/FRR figures.
7. Single machine-wide camera and one scan at a time; no ARM64 build; no multi-face enrollment of several people per account.

## Uninstall

```powershell
.\scripts\uninstall.ps1            # removes provider, service, registry entries, files, models and user data
```

Use the same `-InstallDir` used during installation if you chose a custom location. User data is deleted unless
`-KeepData` is specified. Legacy custom installs without an ownership marker require `-AllowUnmarkedInstallDir`.
A restore point optionally created by the installer is retained; Windows cannot remove
one restore point individually without also risking other restore points.

## Credits & licences

[YuNet](https://github.com/ShiqiYu/libfacedetection) (MIT) and [SFace](https://github.com/zhongyy/SFace) (Apache-2.0) via the
[OpenCV Zoo](https://github.com/opencv/opencv_zoo) · [MiniFASNet / Silent-Face-Anti-Spoofing](https://github.com/minivision-ai/Silent-Face-Anti-Spoofing)
(Apache-2.0) · [ONNX Runtime](https://github.com/microsoft/onnxruntime) (MIT) · inspired by [Howdy](https://github.com/boltgolt/howdy).
Howdy for Windows itself is [MIT licensed](LICENSE). Model files are downloaded separately under their own licences.
