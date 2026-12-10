// Settings & enrollment window: live camera preview, enroll / test / remove, and the main options.
// Plain Win32 + common controls v6, per-monitor DPI aware, no runtime beyond the OS.
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "../common/admin_client.h"
#include "../common/camera.h"
#include "../common/enroll.h"
#include "../common/models.h"
#include "../common/win_util.h"
#include "app.h"

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

using namespace howdy;

namespace {

enum Ids {
  IDC_ACCOUNT = 101, IDC_PASSWORD, IDC_ENROLL, IDC_TEST, IDC_REMOVE, IDC_UPDATEPW, IDC_MODE, IDC_STRICT, IDC_STRICTVAL,
  IDC_UNLOCK, IDC_LOGON, IDC_DML, IDC_SAVE, IDC_STATUS, IDC_ENROLLED, IDC_H1, IDC_H2, IDC_L_ACCOUNT, IDC_L_PASSWORD,
  IDC_L_MODE, IDC_L_STRICT, IDC_NOTE
};
constexpr UINT WM_FRAME = WM_APP + 1, WM_ENROLL_DONE = WM_APP + 2, WM_WORKER_ERROR = WM_APP + 3;
constexpr COLORREF kAccent = RGB(27, 94, 214), kMuted = RGB(96, 104, 116), kGood = RGB(40, 170, 90), kWarn = RGB(235, 140, 30);
constexpr int kPreviewW = 480, kPreviewH = 360;

enum class Mode { Preview, Enroll, Test };

struct Snapshot {
  int w = 0, h = 0;
  std::vector<uint32_t> bgra;
  bool face = false;
  Box box;
  std::wstring hint;
  float score = -1, real = -1;
  std::wstring who;
  size_t progress = 0, target = 8;
  Mode mode = Mode::Preview;
};

class Worker {
 public:
  explicit Worker(HWND hwnd) : hwnd_(hwnd) {}
  ~Worker() { Stop(); }
  void Start() { th_ = std::thread([this] { Run(); }); }
  void Stop() { stop_ = true; if (th_.joinable()) th_.join(); }
  void SetMode(Mode m) { if (m == Mode::Enroll) reset_ = true; mode_ = m; }
  Mode GetMode() const { return mode_; }
  bool Latest(Snapshot& out) {
    std::lock_guard<std::mutex> lk(mu_);
    if (snap_.w == 0) return false;
    out = snap_;
    return true;
  }
  std::vector<std::vector<float>> TakeSamples() {
    std::lock_guard<std::mutex> lk(mu_);
    return std::move(samples_);
  }
  std::wstring TakeError() { std::lock_guard<std::mutex> lk(mu_); return error_; }
  std::atomic<bool> pending{false};

 private:
  void Fail(const std::wstring& m) {
    { std::lock_guard<std::mutex> lk(mu_); error_ = m; }
    PostMessageW(hwnd_, WM_WORKER_ERROR, 0, 0);
  }
  void Run() {
    Config cfg = Config::load(win::ConfigPath());
    Models models;
    std::string err;
    if (!models.load(cfg, err)) { Fail(L"Models not loaded: " + win::Widen(err) + L"  (run scripts\\install.ps1)"); return; }
    Camera cam;
    CameraOptions co;
    co.nameContains = win::Widen(cfg.camera_name);
    co.testSource = win::Widen(cfg.test_source);
    if (!cam.open(co, err)) { Fail(L"Camera: " + win::Widen(err)); return; }

    std::unique_ptr<SampleCollector> col;
    float score = -1, real = -1;
    std::wstring who;
    auto lastProbe = std::chrono::steady_clock::now();
    Mode prev = Mode::Preview;
    while (!stop_) {
      Image f;
      if (!cam.grab(f, 500)) {
        if (cam.failed()) { Fail(L"The camera stopped (unplugged?)."); return; }
        continue;
      }
      Snapshot s;
      s.w = f.w; s.h = f.h;
      s.bgra.resize(size_t(f.w) * f.h);
      for (size_t i = 0; i < s.bgra.size(); ++i) {
        const uint8_t* p = &f.bgr[i * 3];
        s.bgra[i] = uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16);
      }
      Mode m = mode_;
      s.mode = m;
      if (m != prev) { score = real = -1; who.clear(); prev = m; }

      if (m == Mode::Enroll) {
        if (reset_.exchange(false) || !col) col.reset(new SampleCollector(models, cfg));
        Box b;
        auto r = col->feed(f, &b);
        s.face = r != SampleCollector::Result::NoFace && r != SampleCollector::Result::TooDark;
        if (s.face) s.box = b;
        s.progress = col->count();
        s.target = col->target();
        if (r == SampleCollector::Result::Done) {
          { std::lock_guard<std::mutex> lk(mu_); samples_ = col->samples(); }
          mode_ = Mode::Preview;
          s.hint = L"Got it!";
          PostMessageW(hwnd_, WM_ENROLL_DONE, 0, 0);
        } else if (*SampleCollector::Describe(r)) {
          s.hint = SampleCollector::Describe(r);
        } else {
          s.hint = SampleCollector::Prompt(col->count());
        }
      } else {
        Box b;
        if (models.largestFace(f, b)) {
          s.face = true;
          s.box = b;
          if (m == Mode::Test && std::chrono::steady_clock::now() - lastProbe > std::chrono::milliseconds(350)) {
            std::vector<float> e;
            std::wstring perr;
            if (models.emb.embed(f, b, e)) {
              if (!admin::Probe(e, score, who, perr)) { Fail(perr); return; }
              if (models.live.loaded()) models.live.realScore(f, b, real);
            }
            lastProbe = std::chrono::steady_clock::now();
          }
          s.score = score; s.real = real; s.who = who;
          if (m == Mode::Test) {
            wchar_t t[128];
            swprintf_s(t, L"match %.2f (need %.2f)%ls", score, cfg.threshold, score >= cfg.threshold ? L" - recognized" : L"");
            s.hint = t;
          }
        } else {
          s.hint = L"Looking for a face...";
        }
      }
      { std::lock_guard<std::mutex> lk(mu_); snap_ = std::move(s); }
      if (!pending.exchange(true)) PostMessageW(hwnd_, WM_FRAME, 0, 0);
    }
  }

  HWND hwnd_;
  std::thread th_;
  std::atomic<bool> stop_{false}, reset_{false};
  std::atomic<Mode> mode_{Mode::Preview};
  std::mutex mu_;
  Snapshot snap_;
  std::vector<std::vector<float>> samples_;
  std::wstring error_;
};

struct App {
  HWND hwnd = nullptr;
  int dpi = 96;
  HFONT font = nullptr, bold = nullptr;
  std::unique_ptr<Worker> worker;
  Snapshot snap;
  float threshold = 0.45f;
} g;

int S(int v) { return MulDiv(v, g.dpi, 96); }
HWND C(int id) { return GetDlgItem(g.hwnd, id); }

HWND Make(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, bool boldFont = false) {
  HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), g.hwnd, reinterpret_cast<HMENU>(INT_PTR(id)),
                           GetModuleHandleW(nullptr), nullptr);
  SendMessageW(c, WM_SETFONT, WPARAM(boldFont ? g.bold : g.font), TRUE);
  return c;
}

void SetStatus(const std::wstring& t) { SetWindowTextW(C(IDC_STATUS), t.c_str()); }

SecureWString GetSecure(HWND h) {
  int n = GetWindowTextLengthW(h);
  std::vector<wchar_t, ZeroAllocator<wchar_t>> buf(size_t(n) + 1, 0);
  GetWindowTextW(h, buf.data(), n + 1);
  SecureWString s;
  s.assign(buf.data(), size_t(n));
  return s;
}

std::wstring GetText(HWND h) {
  int n = GetWindowTextLengthW(h);
  std::wstring s(size_t(n) + 1, L'\0');
  GetWindowTextW(h, s.data(), n + 1);
  s.resize(size_t(n));
  return s;
}

void RefreshEnrolled() {
  std::vector<admin::UserInfo> users;
  std::wstring err, text;
  if (!admin::List(users, err)) text = L"Service not reachable: " + err;
  else if (users.empty()) text = L"Nobody is enrolled yet.";
  else {
    text = L"Enrolled: ";
    for (size_t i = 0; i < users.size(); ++i) {
      if (i) text += L", ";
      text += users[i].name + (users[i].stale ? L" (password out of date)" : L"");
    }
  }
  SetWindowTextW(C(IDC_ENROLLED), text.c_str());
}

void LoadSettingsIntoControls() {
  Config cfg = Config::load(win::ConfigPath());
  g.threshold = cfg.threshold;
  int sel = cfg.liveness_mode == "off" ? 0 : cfg.liveness_mode == "motion" ? 1 : cfg.liveness_mode == "model" ? 2 : 3;
  SendMessageW(C(IDC_MODE), CB_SETCURSEL, sel, 0);
  SendMessageW(C(IDC_STRICT), TBM_SETPOS, TRUE, LPARAM(std::lround((cfg.threshold - 0.30f) / 0.02f)));
  SendMessageW(C(IDC_UNLOCK), BM_SETCHECK, cfg.unlock_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(C(IDC_LOGON), BM_SETCHECK, cfg.logon_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(C(IDC_DML), BM_SETCHECK, cfg.use_directml ? BST_CHECKED : BST_UNCHECKED, 0);
}

void UpdateStrictLabel() {
  int pos = int(SendMessageW(C(IDC_STRICT), TBM_GETPOS, 0, 0));
  wchar_t t[64];
  swprintf_s(t, L"%.2f", 0.30 + 0.02 * pos);
  SetWindowTextW(C(IDC_STRICTVAL), t);
}

void SaveSettings() {
  Config cfg = Config::load(win::ConfigPath());
  static const char* modes[] = {"off", "motion", "model", "both"};
  int sel = int(SendMessageW(C(IDC_MODE), CB_GETCURSEL, 0, 0));
  cfg.set("liveness_mode", modes[sel < 0 ? 3 : sel]);
  cfg.set("threshold", std::to_string(0.30 + 0.02 * SendMessageW(C(IDC_STRICT), TBM_GETPOS, 0, 0)));
  cfg.set("unlock_enabled", SendMessageW(C(IDC_UNLOCK), BM_GETCHECK, 0, 0) == BST_CHECKED ? "1" : "0");
  cfg.set("logon_enabled", SendMessageW(C(IDC_LOGON), BM_GETCHECK, 0, 0) == BST_CHECKED ? "1" : "0");
  cfg.set("use_directml", SendMessageW(C(IDC_DML), BM_GETCHECK, 0, 0) == BST_CHECKED ? "1" : "0");
  SetStatus(cfg.save(win::ConfigPath()) ? L"Settings saved. They apply the next time you lock your PC."
                                        : L"Could not save settings (is the data folder writable by administrators?).");
}

void SetTestButton(bool on) { SetWindowTextW(C(IDC_TEST), on ? L"Stop test" : L"Test recognition"); }

void Paint(HDC dc) {
  const int pw = S(kPreviewW), ph = S(kPreviewH), ox = S(24), oy = S(24);
  HDC mem = CreateCompatibleDC(dc);
  HBITMAP bmp = CreateCompatibleBitmap(dc, pw, ph);
  HGDIOBJ old = SelectObject(mem, bmp);
  HBRUSH bg = CreateSolidBrush(RGB(22, 26, 34));
  RECT all{0, 0, pw, ph};
  FillRect(mem, &all, bg);
  DeleteObject(bg);
  const Snapshot& s = g.snap;
  if (s.w > 0) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = s.w;
    bi.bmiHeader.biHeight = -s.h;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    SetStretchBltMode(mem, HALFTONE);
    StretchDIBits(mem, pw, 0, -pw, ph, 0, 0, s.w, s.h, s.bgra.data(), &bi, DIB_RGB_COLORS, SRCCOPY);  // mirrored like a mirror
    if (s.face) {
      COLORREF col = RGB(255, 255, 255);
      if (s.mode == Mode::Test && s.score >= 0) col = s.score >= g.threshold ? kGood : kWarn;
      if (s.mode == Mode::Enroll) col = RGB(120, 180, 255);
      HPEN pen = CreatePen(PS_SOLID, S(3), col);
      HGDIOBJ op = SelectObject(mem, pen), ob = SelectObject(mem, GetStockObject(NULL_BRUSH));
      int x1 = int((s.w - s.box.x2) * pw / s.w), x2 = int((s.w - s.box.x1) * pw / s.w);
      int y1 = int(s.box.y1 * ph / s.h), y2 = int(s.box.y2 * ph / s.h);
      RoundRect(mem, x1, y1, x2, y2, S(18), S(18));
      SelectObject(mem, ob);
      SelectObject(mem, op);
      DeleteObject(pen);
    }
    if (s.mode == Mode::Enroll && s.target) {  // progress bar along the top edge
      RECT pr{0, 0, int(pw * s.progress / s.target), S(5)};
      HBRUSH b = CreateSolidBrush(kAccent);
      FillRect(mem, &pr, b);
      DeleteObject(b);
    }
    if (!s.hint.empty()) {
      RECT bar{0, ph - S(40), pw, ph};
      HBRUSH b = CreateSolidBrush(RGB(12, 14, 20));
      FillRect(mem, &bar, b);
      DeleteObject(b);
      SetBkMode(mem, TRANSPARENT);
      SetTextColor(mem, RGB(240, 244, 250));
      HGDIOBJ of = SelectObject(mem, g.font);
      DrawTextW(mem, s.hint.c_str(), -1, &bar, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      SelectObject(mem, of);
    }
  } else {
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, RGB(160, 170, 185));
    HGDIOBJ of = SelectObject(mem, g.font);
    DrawTextW(mem, L"Starting camera...", -1, &all, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(mem, of);
  }
  BitBlt(dc, ox, oy, pw, ph, mem, 0, 0, SRCCOPY);
  SelectObject(mem, old);
  DeleteObject(bmp);
  DeleteDC(mem);
}

void OnEnrollDone() {
  auto samples = g.worker->TakeSamples();
  std::wstring account = GetText(C(IDC_ACCOUNT)), err;
  SecureWString pw = GetSecure(C(IDC_PASSWORD));
  SetStatus(L"Saving...");
  HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
  bool ok = !samples.empty() && admin::Enroll(account, pw, samples, err);
  SetCursor(old);
  if (ok) {
    SetWindowTextW(C(IDC_PASSWORD), L"");
    SetStatus(L"Enrolled. Lock your PC (Win+L) to try it. Your PIN or password will always still work.");
  } else {
    SetStatus(L"Enrollment failed: " + (err.empty() ? std::wstring(L"no samples") : err));
  }
  EnableWindow(C(IDC_ENROLL), TRUE);
  RefreshEnrolled();
}

void OnCommand(int id) {
  std::wstring err;
  switch (id) {
    case IDC_ENROLL: {
      if (GetWindowTextLengthW(C(IDC_PASSWORD)) == 0) { SetStatus(L"Type your Windows password first - it is what face unlock signs in with."); return; }
      SetTestButton(false);
      g.worker->SetMode(Mode::Enroll);
      EnableWindow(C(IDC_ENROLL), FALSE);
      SetStatus(L"Capturing - follow the prompts on the preview.");
      break;
    }
    case IDC_TEST: {
      bool on = g.worker->GetMode() != Mode::Test;
      g.worker->SetMode(on ? Mode::Test : Mode::Preview);
      SetTestButton(on);
      SetStatus(on ? L"Testing: green frame = would unlock." : L"");
      break;
    }
    case IDC_REMOVE: {
      if (MessageBoxW(g.hwnd, L"Remove the face enrollment and the saved password for this account?", L"Howdy for Windows", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
      SetStatus(admin::Remove(GetText(C(IDC_ACCOUNT)), err) ? L"Removed." : L"Failed: " + err);
      RefreshEnrolled();
      break;
    }
    case IDC_UPDATEPW: {
      SecureWString pw = GetSecure(C(IDC_PASSWORD));
      if (pw.empty()) { SetStatus(L"Type the new Windows password first."); return; }
      bool ok = admin::UpdatePassword(GetText(C(IDC_ACCOUNT)), pw, err);
      if (ok) SetWindowTextW(C(IDC_PASSWORD), L"");
      SetStatus(ok ? L"Password updated." : L"Failed: " + err);
      RefreshEnrolled();
      break;
    }
    case IDC_SAVE: SaveSettings(); break;
  }
}

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      g.hwnd = h;
      g.dpi = int(GetDpiForWindow(h));
      NONCLIENTMETRICSW ncm{sizeof ncm};
      SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, UINT(g.dpi));
      g.font = CreateFontIndirectW(&ncm.lfMessageFont);
      LOGFONTW lf = ncm.lfMessageFont;
      lf.lfWeight = FW_SEMIBOLD;
      lf.lfHeight = lf.lfHeight * 12 / 10;
      g.bold = CreateFontIndirectW(&lf);

      wchar_t d[256] = L"", u[256] = L"";
      GetEnvironmentVariableW(L"USERDOMAIN", d, 256);
      GetEnvironmentVariableW(L"USERNAME", u, 256);
      std::wstring acct = std::wstring(d) + L"\\" + u;

      const int X = 528, W = 268;
      Make(L"STATIC", L"Face unlock", SS_LEFT, X, 22, W, 26, IDC_H1, true);
      Make(L"STATIC", L"Windows account", SS_LEFT, X, 58, W, 18, IDC_L_ACCOUNT);
      Make(L"EDIT", acct.c_str(), WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, X, 78, W, 26, IDC_ACCOUNT);
      Make(L"STATIC", L"Windows password", SS_LEFT, X, 112, W, 18, IDC_L_PASSWORD);
      Make(L"EDIT", L"", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL | WS_TABSTOP, X, 132, W, 26, IDC_PASSWORD);
      Make(L"BUTTON", L"Enroll my face", BS_DEFPUSHBUTTON | WS_TABSTOP, X, 172, W, 36, IDC_ENROLL);
      Make(L"BUTTON", L"Test recognition", BS_PUSHBUTTON | WS_TABSTOP, X, 216, 130, 32, IDC_TEST);
      Make(L"BUTTON", L"Remove", BS_PUSHBUTTON | WS_TABSTOP, X + 138, 216, 130, 32, IDC_REMOVE);
      Make(L"BUTTON", L"Update saved password only", BS_PUSHBUTTON | WS_TABSTOP, X, 256, W, 30, IDC_UPDATEPW);

      Make(L"STATIC", L"Settings", SS_LEFT, X, 306, W, 26, IDC_H2, true);
      Make(L"STATIC", L"Anti-spoofing", SS_LEFT, X, 338, 90, 18, IDC_L_MODE);
      HWND mode = Make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, X + 96, 334, W - 96, 200, IDC_MODE);
      for (const wchar_t* t : {L"Off", L"Motion check only", L"Model only", L"Model + motion"}) SendMessageW(mode, CB_ADDSTRING, 0, LPARAM(t));
      Make(L"STATIC", L"Strictness", SS_LEFT, X, 372, 90, 18, IDC_L_STRICT);
      HWND tb = Make(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, X + 90, 366, W - 140, 28, IDC_STRICT);
      SendMessageW(tb, TBM_SETRANGE, TRUE, MAKELPARAM(0, 20));
      Make(L"STATIC", L"0.45", SS_RIGHT, X + W - 44, 372, 44, 18, IDC_STRICTVAL);
      Make(L"BUTTON", L"Use on the lock screen", BS_AUTOCHECKBOX | WS_TABSTOP, X, 406, W, 22, IDC_UNLOCK);
      Make(L"BUTTON", L"Use on the sign-in screen", BS_AUTOCHECKBOX | WS_TABSTOP, X, 432, W, 22, IDC_LOGON);
      Make(L"BUTTON", L"Use GPU (DirectML builds only)", BS_AUTOCHECKBOX | WS_TABSTOP, X, 458, W, 22, IDC_DML);
      Make(L"BUTTON", L"Save settings", BS_PUSHBUTTON | WS_TABSTOP, X, 490, W, 32, IDC_SAVE);

      Make(L"STATIC", L"", SS_LEFT, 24, 394, 480, 40, IDC_NOTE);
      SetWindowTextW(C(IDC_NOTE),
                     L"Face unlock supplements your PIN / password - it never replaces them. A regular webcam cannot "
                     L"stop a good photo or video, so don't rely on it for sensitive machines.");
      Make(L"STATIC", L"", SS_LEFT, 24, 446, 480, 40, IDC_ENROLLED);
      Make(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, 24, 494, 480, 40, IDC_STATUS);
      LoadSettingsIntoControls();
      UpdateStrictLabel();
      RefreshEnrolled();
      g.worker.reset(new Worker(h));
      g.worker->Start();
      return 0;
    }
    case WM_HSCROLL:
      if (HWND(lp) == C(IDC_STRICT)) {
        UpdateStrictLabel();
        g.threshold = float(0.30 + 0.02 * SendMessageW(C(IDC_STRICT), TBM_GETPOS, 0, 0));
      }
      return 0;
    case WM_COMMAND:
      if (HIWORD(wp) == BN_CLICKED) OnCommand(LOWORD(wp));
      return 0;
    case WM_FRAME:
      g.worker->Latest(g.snap);
      g.worker->pending = false;
      {
        RECT r{S(24), S(24), S(24 + kPreviewW), S(24 + kPreviewH)};
        InvalidateRect(h, &r, FALSE);
      }
      return 0;
    case WM_ENROLL_DONE: OnEnrollDone(); return 0;
    case WM_WORKER_ERROR:
      SetStatus(g.worker->TakeError());
      EnableWindow(C(IDC_ENROLL), FALSE);
      EnableWindow(C(IDC_TEST), FALSE);
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(h, &ps);
      Paint(dc);
      EndPaint(h, &ps);
      return 0;
    }
    case WM_CTLCOLORSTATIC: {
      HDC dc = HDC(wp);
      int id = GetDlgCtrlID(HWND(lp));
      SetBkMode(dc, TRANSPARENT);
      if (id == IDC_H1 || id == IDC_H2) SetTextColor(dc, kAccent);
      else if (id == IDC_NOTE || id == IDC_ENROLLED) SetTextColor(dc, kMuted);
      else SetTextColor(dc, RGB(30, 34, 42));
      return LRESULT(GetStockObject(WHITE_BRUSH));
    }
    case WM_DESTROY:
      g.worker.reset();  // stops the camera thread; the process exits right after
      DeleteObject(g.font);
      DeleteObject(g.bold);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

int RunGui(HINSTANCE inst, int show) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  INITCOMMONCONTROLSEX icc{sizeof icc, ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&icc);

  WNDCLASSEXW wc{sizeof wc};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
  wc.lpszClassName = L"HowdyForWindowsApp";
  wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  RegisterClassExW(&wc);

  const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
  UINT dpi = GetDpiForSystem();
  RECT r{0, 0, MulDiv(824, dpi, 96), MulDiv(552, dpi, 96)};
  AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
  HWND h = CreateWindowExW(0, wc.lpszClassName, L"Howdy for Windows", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left,
                           r.bottom - r.top, nullptr, nullptr, inst, nullptr);
  if (!h) return 1;
  int corner = 2;  // DWMWCP_ROUND
  DwmSetWindowAttribute(h, 33, &corner, sizeof corner);
  ShowWindow(h, show);
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) {
    if (!IsDialogMessageW(h, &m)) {
      TranslateMessage(&m);
      DispatchMessageW(&m);
    }
  }
  return 0;
}
