# Security Policy

## Supported versions

| Version | Supported |
|---|---|
| 0.2.x (alpha) | ✅ security fixes |
| 0.1.x (alpha) | ❌ |
| anything older / unreleased branches | ❌ |

This project is **alpha** software that has not had an external security review. Do not rely on it to protect
sensitive systems.

## Reporting a vulnerability

Please report privately - **do not open a public issue**.

1. Preferred: GitHub → *Security* tab → **Report a vulnerability** (private advisory) on this repository.
2. Alternative: e-mail `theterryaki@gmail.com`

Include affected version, Windows build, reproduction steps and impact. You can expect an acknowledgement within
**7 days** and a status update within **30 days**. We aim to ship a fix or mitigation within **90 days** and will credit
you in the advisory unless you prefer otherwise. Please give us that window before public disclosure. Good-faith
research that avoids harming other people's systems or data is welcome.

**Out of scope as "vulnerabilities"** (documented limitations - see below): defeating the recogniser with a photo,
video or mask; attacks that need Administrator/SYSTEM on the machine; attacks that need physical access to an
unencrypted disk.

## Threat model

### What is protected, and from whom

| Asset | Where it lives | Protection |
|---|---|---|
| Face templates (embeddings, not images) | `%ProgramData%\HowdyForWindows\users\*.rec` | DPAPI `CRYPTPROTECT_LOCAL_MACHINE` + per-install 32-byte entropy; directory ACL SYSTEM + Administrators only |
| Stored Windows password | same record, separate DPAPI blob | same; decrypted **only after** a successful match |
| Entropy file | `...\entropy.bin` | SYSTEM-only ACL |
| Camera frames | memory only | never written to disk or logs |
| Password in transit | service → provider | pipe DACL `SYSTEM` only; client must be `%SystemRoot%\System32\LogonUI.exe`; `PIPE_REJECT_REMOTE_CLIENTS`; first-instance flag blocks pipe squatting |
| Password in memory | service, provider, app | `SecureWString` / `SecureBytes` (zero-on-free, `SecureZeroMemory`); OS-allocated DPAPI output wiped before free |
| Settings changes / enrollment | admin pipe | DACL SYSTEM + Administrators; the app verifies the server is LocalSystem before sending a password; passwords validated with `LogonUser` before storing |

Attacker model: a **local standard user or remote attacker** must not be able to read templates/credentials, drive the
camera, or enroll/alter users. A **bystander with physical access to a locked PC** is the main realistic adversary for the
feature itself (see spoofing). Administrators/SYSTEM, kernel malware and firmware attackers are out of scope.

### 2D camera spoofing (inherent limit)

An RGB webcam has no depth or infrared texture. Consequently:

* High-quality **printed photos, screen replays and video** of the enrolled person may be accepted. MiniFASNet (a passive
  texture/moire classifier) catches many cheap attempts but is **not** a certified presentation-attack-detection system.
* The landmark **micro-movement** check is a speed bump only: video replays and sensor noise can satisfy it.
* Attackers can obtain your face from social media. Treat a successful face match as *convenience*, not proof of identity.
* Mitigations in the product: face unlock is **off by default** on both the lock screen and sign-in screen; enabling it is
  an explicit opt-in. When enabled with the default settings, `liveness_mode=both`, minimum face size, consecutive-frame
  agreement, a strict threshold, and a cool-down after repeated failures provide additional friction, not strong authentication.
  Upgrades preserve existing settings, so check both `unlock_enabled` and `liveness_mode` on installations created by earlier
  versions (`off` remains possible).
* Mitigations you should apply: **BitLocker** (TPM + PIN), strong account password, keep `logon_enabled=0`, raise `threshold`
  on shared/public spaces, or don't use the feature on sensitive devices.

### DPAPI credential storage

Face unlock must be able to sign in **before any user is authenticated**, so the password cannot be protected by a key derived
from the user's own credentials. We therefore use machine-scope DPAPI plus an ACL'd entropy file. What this means:

* A non-admin local process cannot read the files (ACL) and, even with a copy of a blob, lacks the entropy.
* **Any process running as Administrator/SYSTEM can recover the stored password**, exactly as with Windows *AutoAdminLogon* /
  LSA secrets. If an attacker already has that level, the password is not your main problem, but it may be reused elsewhere.
* Machine DPAPI keys live on the system drive. **Without full-disk encryption, an offline attacker can extract and decrypt the
  record.** Use BitLocker.
* The `KERB_INTERACTIVE_*_LOGON` buffer handed to LogonUI is allocated with `CoTaskMemAlloc` and owned by LogonUI/LSA after
  `GetSerialization`; we cannot wipe it.
* Because the stored password is replayed, **changing your password invalidates it** (face unlock pauses itself after one rejection
  to avoid lockout loops - `update-password` fixes it).

### Other design points

* The DLL in `LogonUI.exe` has no ML/camera code and ignores messages that fail length/format validation. The wire parser is
  bounds-checked and unit-tested for truncated / oversized frames.
* Fail-safe: no failure path removes PIN/password sign-in (see README).
* Models run inside a SYSTEM service: a tampered `.onnx` is code-adjacent. Install directory is admin-write only, and pinned
  SHA-256 values in `models.json` are verified by the installer and release CI.
* Biometric templates are personal data. They never leave the machine and are deleted by `uninstall.ps1` (unless `-KeepData`).
* `HOWDY_ENABLE_TEST_SOURCES` builds weaken the pipe client check and allow video input; they are for VMs only and are never built by CI releases.

### Known gaps (alpha)

No external audit · no signed binaries · no tamper-evident logs · camera-injection by an administrator (virtual camera) is not
detected · single global camera · thresholds not calibrated against a measured dataset.
