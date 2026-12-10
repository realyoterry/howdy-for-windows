# Changelog

## 0.1.0 - initial release

First public version. **Alpha:** written without access to a Windows build machine or a lock-screen test
environment; see "Known limitations" in the README before trusting it with a real machine.

- Credential Provider (`howdy_provider.dll`): "Face unlock" tile for lock screen / sign-in; fails closed to PIN/password.
- SYSTEM service (`howdy_service.exe`): Media Foundation capture, YuNet detection, SFace embeddings,
  MiniFASNet + landmark-motion anti-spoofing, DPAPI-protected template and credential store.
- Named-pipe IPC with strict DACLs (SYSTEM only for the provider pipe, SYSTEM + Administrators for the admin pipe).
- Settings app (`howdy_app.exe`): live preview, enroll, test, settings; plus a CLI.
- Scripts: install / uninstall / model + ONNX Runtime fetch / `emergency-disable.bat`.
- CI: Windows build + tests + ZIP packaging; GitHub release on `v*` tags.
