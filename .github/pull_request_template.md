## What & why

## How I tested
- [ ] `ctest` passes (portable unit tests)
- [ ] Tried in a **VM with a snapshot** (not my daily machine)
- [ ] Verified PIN/password sign-in still works when the camera is covered / unplugged / the service is stopped

## Checklist
- [ ] No secrets in `std::wstring`/`std::string` (use `SecureWString` / `SecureBytes`)
- [ ] No exception can cross the COM boundary in the provider
- [ ] Docs updated (README / SECURITY.md) if behaviour or threat model changed
