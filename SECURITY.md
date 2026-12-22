# Security Policy

## Threat Model & Limitations

WinHowdy is a convenience authentication tool using a standard **2D RGB webcam**. Unlike hardware IR depth cameras (such as Windows Hello IR), RGB webcams cannot guarantee 3D depth liveness.

- **Recommended use**: Personal desktops/laptops where convenience matters and physical access is generally trusted.
- **Not recommended for**: High-security environments, shared workstations, or devices protecting regulated/sensitive corporate data.
- **Mitigations built into WinHowdy**:
  - Configurable cosine similarity threshold (`matchThreshold`)
  - Consecutive multi-frame match confirmation (`confirmFrames`)
  - Optional frame-to-frame motion delta anti-spoof check (`livenessMode`: `Off` / `Standard` / `Strict`)
  - Bounded scan timeout and retry budget
  - Face profiles store **128-d L2-normalized embedding vectors**, not raw photos

## How Your Windows Password Is Stored

WinHowdy requires your Windows account password to unlock the session via `KERB_INTERACTIVE_UNLOCK_LOGON`.

- Your password is **never** stored in plaintext and **never** written to logs.
- It is encrypted using **Windows DPAPI** (`CryptProtectData` with `CRYPTPROTECT_LOCAL_MACHINE` and application entropy) in `%ProgramData%\WinHowdy\vault.dat`.
- On install, `%ProgramData%\WinHowdy\vault.dat` ACLs are restricted to **`SYSTEM`** and **`Administrators`**.
- Memory buffers holding decrypted passwords are cleared with `SecureZeroMemory` immediately after packing credentials for `LogonUI.exe`.
- Because `LogonUI.exe` runs as `SYSTEM` before user sign-in, any local **Administrator / SYSTEM** account on the machine can technically decrypt `LocalMachine`-scoped DPAPI blobs. This is an inherent tradeoff of pre-logon credential providers.

## Safe Recovery

WinHowdy **never** disables, replaces, or modifies your built-in Windows Password or PIN sign-in providers. If WinHowdy fails, you can always:
1. Click **Cancel / Use PIN** on the WinHowdy tile, then choose **Sign-in options** to use your PIN or Password.
2. Uninstall cleanly via `scripts\Uninstall.ps1` (as Administrator), or in Safe Mode by deleting the CLSID registry key:
   - `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\{A7C8E4B2-5F19-4D3A-9C61-2B8E4F7D0A15}`

## Reporting a Vulnerability

If you discover a security vulnerability in WinHowdy, please **do not** open a public issue with exploit details. Instead, use **GitHub Security Advisories** (private vulnerability reporting) in this repository, or contact the maintainer privately with:
- A clear description of the issue and impact
- Steps to reproduce
- Your Windows version and WinHowdy build/version
