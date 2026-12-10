#include <fcntl.h>
#include <io.h>
#include <windows.h>

#include <chrono>
#include <cstdio>
#include <string>

#include "../common/admin_client.h"
#include "../common/camera.h"
#include "../common/enroll.h"
#include "../common/models.h"
#include "../common/version.h"
#include "../common/win_util.h"
#include "app.h"

using namespace howdy;

namespace {

void AttachConsoleIo() {
  if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
  FILE* f;
  freopen_s(&f, "CONOUT$", "w", stdout);
  freopen_s(&f, "CONOUT$", "w", stderr);
  _setmode(_fileno(stdout), _O_U16TEXT);  // wide output only from here on
  _setmode(_fileno(stderr), _O_U16TEXT);
}

void Usage() {
  wprintf(L"Howdy for Windows %ls\n\n"
          L"Usage: howdy_app.exe <command> [options]   (run from an elevated terminal)\n\n"
          L"  status                      service / enrollment overview\n"
          L"  list                        enrolled accounts\n"
          L"  enroll [--user NAME]        capture your face and store it with your Windows password\n"
          L"  update-password [--user N]  re-save the Windows password after it changed\n"
          L"  remove [--user NAME]        delete an enrollment\n"
          L"  test                        live match scores for ~8 seconds\n"
          L"  config list | get KEY | set KEY VALUE\n"
          L"  help\n\n"
          L"With no arguments the settings window opens.\n",
          HOWDY_VERSION_W);
}

std::wstring DefaultUser() {
  wchar_t d[256] = L"", u[256] = L"";
  GetEnvironmentVariableW(L"USERDOMAIN", d, 256);
  GetEnvironmentVariableW(L"USERNAME", u, 256);
  return std::wstring(d) + L"\\" + u;
}

std::wstring UserArg(int argc, wchar_t** argv) {
  for (int i = 2; i + 1 < argc; ++i) if (wcscmp(argv[i], L"--user") == 0) return argv[i + 1];
  return DefaultUser();
}

bool ReadPassword(SecureWString& out) {
  std::vector<wchar_t, ZeroAllocator<wchar_t>> buf(257, 0);
  HANDLE in = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  if (in == INVALID_HANDLE_VALUE) {
    wprintf(L"\nCannot open console input (error %lu).\n", GetLastError());
    return false;
  }
  DWORD mode = 0;
  if (!GetConsoleMode(in, &mode)) {
    DWORD error = GetLastError();
    CloseHandle(in);
    wprintf(L"\nCannot read console mode (error %lu); password input cancelled.\n", error);
    return false;
  }
  if (!SetConsoleMode(in, mode & ~ENABLE_ECHO_INPUT)) {
    DWORD error = GetLastError();
    CloseHandle(in);
    wprintf(L"\nCannot disable password echo (error %lu); password input cancelled.\n", error);
    return false;
  }
  DWORD n = 0;
  BOOL ok = ReadConsoleW(in, buf.data(), 256, &n, nullptr);
  DWORD readError = ok ? ERROR_SUCCESS : GetLastError();
  BOOL restored = SetConsoleMode(in, mode);
  DWORD restoreError = restored ? ERROR_SUCCESS : GetLastError();
  BOOL closed = CloseHandle(in);
  DWORD closeError = closed ? ERROR_SUCCESS : GetLastError();
  wprintf(L"\n");
  while (n && (buf[n - 1] == L'\r' || buf[n - 1] == L'\n')) --n;
  bool valid = true;
  if (!ok) {
    wprintf(L"Could not read the password (error %lu).\n", readError);
    valid = false;
  }
  if (!restored) {
    wprintf(L"Could not restore console input mode (error %lu); password input cancelled.\n", restoreError);
    valid = false;
  }
  if (!closed) {
    wprintf(L"Could not close the console input handle (error %lu); password input cancelled.\n", closeError);
    valid = false;
  }
  if (!valid) return false;
  if (n == 0) {
    wprintf(L"No password entered.\n");
    return false;
  }
  out.assign(buf.data(), n);
  return true;
}

bool LoadModels(const Config& cfg, Models& m) {
  std::string err;
  if (!m.load(cfg, err)) { wprintf(L"Cannot load models: %ls\nRun scripts\\install.ps1 (or scripts\\fetch-models.ps1).\n", win::Widen(err).c_str()); return false; }
  return true;
}

bool OpenCamera(const Config& cfg, Camera& cam) {
  CameraOptions co;
  co.nameContains = win::Widen(cfg.camera_name);
  co.testSource = win::Widen(cfg.test_source);
  std::string err;
  if (!cam.open(co, err)) { wprintf(L"Camera problem: %ls\n", win::Widen(err).c_str()); return false; }
  wprintf(L"Using camera: %ls\n", cam.deviceName().c_str());
  return true;
}

int CmdEnroll(int argc, wchar_t** argv, bool passwordOnly) {
  std::wstring user = UserArg(argc, argv);
  wprintf(L"Account: %ls\nWindows password (not shown): ", user.c_str());
  SecureWString pw;
  if (!ReadPassword(pw)) return 1;
  std::wstring err;
  if (passwordOnly) {
    if (!admin::UpdatePassword(user, pw, err)) { wprintf(L"Failed: %ls\n", err.c_str()); return 1; }
    wprintf(L"Password updated.\n");
    return 0;
  }
  Config cfg = Config::load(win::ConfigPath());
  Models models;
  Camera cam;
  if (!LoadModels(cfg, models) || !OpenCamera(cfg, cam)) return 1;
  SampleCollector sc(models, cfg);
  wprintf(L"\nStay in good light, face the camera. Capturing %zu samples...\n", sc.target());
  auto t0 = std::chrono::steady_clock::now();
  size_t shown = size_t(-1);
  while (sc.count() < sc.target()) {
    if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(60)) { wprintf(L"Timed out.\n"); return 1; }
    if (sc.count() != shown) { wprintf(L"  [%zu/%zu] %ls\n", sc.count() + 1, sc.target(), SampleCollector::Prompt(sc.count())); shown = sc.count(); }
    Image f;
    if (!cam.grab(f, 1000)) { if (cam.failed()) { wprintf(L"Camera stopped.\n"); return 1; } continue; }
    sc.feed(f);
  }
  wprintf(L"Saving...\n");
  if (!admin::Enroll(user, pw, sc.samples(), err)) { wprintf(L"Failed: %ls\n", err.c_str()); return 1; }
  wprintf(L"Enrolled. Lock your PC (Win+L) to try it. Remember: your PIN/password always still works.\n");
  return 0;
}

int CmdTest() {
  Config cfg = Config::load(win::ConfigPath());
  Models models;
  Camera cam;
  if (!LoadModels(cfg, models) || !OpenCamera(cfg, cam)) return 1;
  wprintf(L"Threshold is %.2f. Showing scores for 8 seconds...\n", cfg.threshold);
  auto t0 = std::chrono::steady_clock::now();
  auto lastPrint = t0;
  while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(8)) {
    Image f;
    if (!cam.grab(f, 1000)) continue;
    Box face;
    if (!models.largestFace(f, face)) continue;
    std::vector<float> e;
    if (!models.emb.embed(f, face, e)) continue;
    float score = -1, real = -1;
    std::wstring who, err;
    if (!admin::Probe(e, score, who, err)) { wprintf(L"%ls\n", err.c_str()); return 1; }
    if (models.live.loaded()) models.live.realScore(f, face, real);
    if (std::chrono::steady_clock::now() - lastPrint > std::chrono::milliseconds(500)) {
      wprintf(L"  face %3.0fpx  match %.2f %ls  (%ls)", face.w(), score, score >= cfg.threshold ? L"PASS" : L"fail", who.c_str());
      if (real >= 0) wprintf(L"  real %.2f %ls", real, real >= cfg.liveness_threshold ? L"PASS" : L"fail");
      wprintf(L"\n");
      lastPrint = std::chrono::steady_clock::now();
    }
  }
  return 0;
}

int CmdConfig(int argc, wchar_t** argv) {
  Config cfg = Config::load(win::ConfigPath());
  std::wstring sub = argc > 2 ? argv[2] : L"list";
  if (sub == L"list") {
    for (auto& kv : cfg.all()) wprintf(L"%ls = %ls\n", win::Widen(kv.first).c_str(), win::Widen(kv.second).c_str());
    return 0;
  }
  if (sub == L"get" && argc > 3) {
    std::string v;
    if (!cfg.get(win::Narrow(argv[3]), v)) { wprintf(L"Unknown key.\n"); return 1; }
    wprintf(L"%ls\n", win::Widen(v).c_str());
    return 0;
  }
  if (sub == L"set" && argc > 4) {
    std::string err;
    if (!cfg.set(win::Narrow(argv[3]), win::Narrow(argv[4]), &err)) { wprintf(L"%ls\n", win::Widen(err).c_str()); return 1; }
    if (!cfg.save(win::ConfigPath())) { wprintf(L"Could not write %ls (administrator rights needed).\n", win::ConfigPath().c_str()); return 1; }
    wprintf(L"Saved.\n");
    return 0;
  }
  Usage();
  return 1;
}

}  // namespace

int RunCli(int argc, wchar_t** argv) {
  AttachConsoleIo();
  std::wstring cmd = argv[1];
  if (cmd == L"help" || cmd == L"--help" || cmd == L"-h" || cmd == L"/?") { Usage(); return 0; }
  if (!win::IsElevated()) { wprintf(L"Please run this from an elevated (Administrator) terminal.\n"); return 1; }
  std::wstring err;
  if (cmd == L"status") {
    std::wstring ver;
    if (!admin::Ping(ver, err)) { wprintf(L"Service: NOT reachable (%ls)\n", err.c_str()); return 1; }
    wprintf(L"Service: running, version %ls\nConfig:  %ls\n", ver.c_str(), win::ConfigPath().c_str());
    cmd = L"list";
  }
  if (cmd == L"list") {
    std::vector<admin::UserInfo> users;
    if (!admin::List(users, err)) { wprintf(L"%ls\n", err.c_str()); return 1; }
    if (users.empty()) wprintf(L"No accounts enrolled.\n");
    for (auto& u : users) wprintf(L"  %ls  (%u samples)%ls\n", u.name.c_str(), u.templates, u.stale ? L"  ** saved password rejected - run update-password **" : L"");
    return 0;
  }
  if (cmd == L"enroll") return CmdEnroll(argc, argv, false);
  if (cmd == L"update-password") return CmdEnroll(argc, argv, true);
  if (cmd == L"remove") {
    if (!admin::Remove(UserArg(argc, argv), err)) { wprintf(L"Failed: %ls\n", err.c_str()); return 1; }
    wprintf(L"Removed.\n");
    return 0;
  }
  if (cmd == L"test") return CmdTest();
  if (cmd == L"config") return CmdConfig(argc, argv);
  Usage();
  return 1;
}
