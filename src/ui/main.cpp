#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../core/camera.hpp"
#include "../core/config.hpp"
#include "../core/face_engine.hpp"
#include "../core/logger.hpp"
#include "../core/paths.hpp"
#include "../core/vault.hpp"

using namespace winhowdy;

// Control IDs
enum CtrlId {
    IDC_NAV_DASH = 1001,
    IDC_NAV_ENROLL,
    IDC_NAV_VAULT,
    IDC_NAV_SETTINGS,
    IDC_NAV_SETUP,

    IDC_BTN_CAM_TOGGLE = 1101,
    IDC_EDIT_PROFILE_NAME = 1201,
    IDC_BTN_ENROLL_START,
    IDC_LIST_PROFILES,
    IDC_BTN_DELETE_PROFILE,

    IDC_EDIT_PASSWORD = 1301,
    IDC_BTN_SAVE_VAULT,
    IDC_BTN_TEST_VAULT,
    IDC_BTN_CLEAR_VAULT,

    IDC_CHK_ENABLED = 1401,
    IDC_CHK_LOGON,
    IDC_CHK_UNLOCK,
    IDC_CHK_AUTOSTART,
    IDC_CHK_VERBOSE,
    IDC_CMB_CAMERA,
    IDC_SLD_THRESHOLD,
    IDC_LBL_THRESHOLD_VAL,
    IDC_EDIT_TIMEOUT,
    IDC_EDIT_CONFIRM,
    IDC_CMB_LIVENESS,
    IDC_EDIT_BRIGHTNESS,
    IDC_BTN_SAVE_SETTINGS,

    IDC_BTN_INSTALL = 1501,
    IDC_BTN_UNINSTALL,
    IDC_BTN_OPEN_LOGS,
    IDC_BTN_OPEN_DATA,
    IDC_BTN_LOCK_NOW
};

static const UINT WM_APP_FRAME_READY = WM_APP + 10;
static const UINT WM_APP_ENROLL_DONE = WM_APP + 11;
static const UINT WM_APP_STATUS = WM_APP + 12;

// Dark theme palette
static const COLORREF CLR_BG        = RGB(17, 20, 27);
static const COLORREF CLR_SIDEBAR   = RGB(22, 26, 36);
static const COLORREF CLR_CARD      = RGB(28, 33, 45);
static const COLORREF CLR_TEXT      = RGB(235, 240, 248);
static const COLORREF CLR_MUTED     = RGB(148, 163, 184);
static const COLORREF CLR_ACCENT    = RGB(56, 189, 248);
static const COLORREF CLR_GREEN     = RGB(34, 197, 94);
static const COLORREF CLR_AMBER     = RGB(245, 158, 11);
static const COLORREF CLR_RED       = RGB(239, 68, 68);

struct AppState {
    HWND hwnd = nullptr;
    HFONT hFontTitle = nullptr;
    HFONT hFontSub = nullptr;
    HFONT hFontBody = nullptr;
    HFONT hFontBold = nullptr;
    HBRUSH hBrushBg = nullptr;
    HBRUSH hBrushSidebar = nullptr;
    HBRUSH hBrushCard = nullptr;

    int activeTab = 0; // 0=Dash, 1=Enroll, 2=Vault, 3=Settings, 4=Setup

    AppConfig config;
    ProfileStore profiles;
    std::vector<CameraDevice> cameras;
    std::wstring userDomain, userName, userSid;

    // Live camera thread
    std::thread camThread;
    std::atomic<bool> camRunning{false};
    std::atomic<bool> camStopReq{false};
    std::mutex frameMutex;
    FrameBGR latestFrame;
    FrameDiagnostics latestDiag;
    std::wstring camStatusText = L"Camera idle";

    // Guided enrollment state
    std::atomic<bool> enrolling{false};
    std::atomic<int> enrollTargetSamples{5};
    std::atomic<int> enrollCaptured{0};
    std::string enrollName;
    std::vector<std::vector<float>> enrollEmbeddings;
    std::wstring enrollPrompt;
    std::wstring enrollHint;
    std::chrono::steady_clock::time_point lastEnrollCapture{};

    // Toast / inline message
    std::wstring statusMessage;

    // Control handles grouped by tab
    std::vector<HWND> navBtns;
    std::vector<HWND> tabCtrls[5];

    // Individual frequently updated controls
    HWND btnCamToggle = nullptr;
    HWND editProfileName = nullptr;
    HWND btnEnrollStart = nullptr;
    HWND listProfiles = nullptr;
    HWND btnDeleteProfile = nullptr;
    HWND editPassword = nullptr;
    HWND chkEnabled = nullptr, chkLogon = nullptr, chkUnlock = nullptr, chkAutoStart = nullptr, chkVerbose = nullptr;
    HWND cmbCamera = nullptr, sldThreshold = nullptr, lblThresholdVal = nullptr;
    HWND editTimeout = nullptr, editConfirm = nullptr, cmbLiveness = nullptr, editBrightness = nullptr;
};

static AppState g_app;

static std::string NowIsoString() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &t);
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
    return buf;
}

static void SetDarkTitleBar(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
}

static HWND MakeCtrl(const wchar_t* cls, const wchar_t* text, DWORD style,
                     int x, int y, int w, int h, HWND parent, int id, HFONT font) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | style, x, y, w, h, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                             GetModuleHandleW(nullptr), nullptr);
    if (font) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return c;
}

static void SetStatusMsg(const std::wstring& msg) {
    g_app.statusMessage = msg;
    InvalidateRect(g_app.hwnd, nullptr, FALSE);
}

static void RefreshProfilesList() {
    if (!g_app.listProfiles) return;
    SendMessageW(g_app.listProfiles, LB_RESETCONTENT, 0, 0);
    for (const auto& p : g_app.profiles.profiles) {
        std::wstring line = paths::Utf8ToWide(p.name) + L"  (" +
                            std::to_wstring(p.embeddings.size()) + L" poses)  —  " +
                            paths::Utf8ToWide(p.createdAt);
        SendMessageW(g_app.listProfiles, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
    }
}

static void SyncConfigToControls() {
    SendMessageW(g_app.chkEnabled, BM_SETCHECK, g_app.config.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_app.chkLogon, BM_SETCHECK, g_app.config.enableOnLogon ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_app.chkUnlock, BM_SETCHECK, g_app.config.enableOnUnlock ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_app.chkAutoStart, BM_SETCHECK, g_app.config.autoStartScan ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_app.chkVerbose, BM_SETCHECK, g_app.config.verboseLogging ? BST_CHECKED : BST_UNCHECKED, 0);

    SendMessageW(g_app.cmbCamera, CB_RESETCONTENT, 0, 0);
    if (g_app.cameras.empty()) {
        SendMessageW(g_app.cmbCamera, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Default RGB Camera"));
        SendMessageW(g_app.cmbCamera, CB_SETCURSEL, 0, 0);
    } else {
        for (const auto& c : g_app.cameras) {
            SendMessageW(g_app.cmbCamera, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(c.friendlyName.c_str()));
        }
        int sel = (g_app.config.cameraIndex >= 0 && g_app.config.cameraIndex < (int)g_app.cameras.size())
            ? g_app.config.cameraIndex : 0;
        SendMessageW(g_app.cmbCamera, CB_SETCURSEL, sel, 0);
    }

    int thVal = static_cast<int>(g_app.config.matchThreshold * 100.0f + 0.5f);
    SendMessageW(g_app.sldThreshold, TBM_SETPOS, TRUE, thVal);
    wchar_t thBuf[64]{};
    swprintf_s(thBuf, L"%.2f (%s)", g_app.config.matchThreshold,
               thVal >= 50 ? L"Strict" : (thVal >= 40 ? L"Balanced" : L"Relaxed"));
    SetWindowTextW(g_app.lblThresholdVal, thBuf);

    SetWindowTextW(g_app.editTimeout, std::to_wstring(g_app.config.scanTimeoutSec).c_str());
    SetWindowTextW(g_app.editConfirm, std::to_wstring(g_app.config.confirmFrames).c_str());
    SetWindowTextW(g_app.editBrightness, std::to_wstring(g_app.config.minBrightness).c_str());

    SendMessageW(g_app.cmbLiveness, CB_SETCURSEL, static_cast<int>(g_app.config.livenessMode), 0);
}

static void StopCamera() {
    g_app.camStopReq.store(true);
    g_app.enrolling.store(false);
    if (g_app.camThread.joinable()) {
        g_app.camThread.join();
    }
    g_app.camRunning.store(false);
    if (g_app.btnCamToggle) {
        SetWindowTextW(g_app.btnCamToggle, L"Start Live Camera");
    }
    g_app.camStatusText = L"Camera stopped";
    InvalidateRect(g_app.hwnd, nullptr, FALSE);
}

static const wchar_t* PosePrompt(int idx) {
    switch (idx) {
    case 0: return L"Pose 1/5: Look straight at the camera";
    case 1: return L"Pose 2/5: Turn your head slightly LEFT";
    case 2: return L"Pose 3/5: Turn your head slightly RIGHT";
    case 3: return L"Pose 4/5: Tilt your head slightly UP";
    default: return L"Pose 5/5: Tilt your head slightly DOWN";
    }
}

static void CameraLoop() {
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool shouldUninit = (hrCo == S_OK || hrCo == S_FALSE);

    CameraCapture cam;
    std::wstring err;
    if (!cam.Open(g_app.config.cameraIndex, g_app.config.preferredCameraId, 640, 480, &err)) {
        {
            std::lock_guard<std::mutex> lock(g_app.frameMutex);
            g_app.camStatusText = err.empty() ? L"Failed to open camera" : err;
        }
        PostMessageW(g_app.hwnd, WM_APP_STATUS, 0, 0);
        g_app.camRunning.store(false);
        if (shouldUninit) CoUninitialize();
        return;
    }

    FaceEngine engine;
    if (!engine.Initialize(paths::YuNetModelPath(), paths::SFaceModelPath(), &err)) {
        cam.Close();
        {
            std::lock_guard<std::mutex> lock(g_app.frameMutex);
            g_app.camStatusText = err.empty() ? L"ONNX model load failed" : err;
        }
        PostMessageW(g_app.hwnd, WM_APP_STATUS, 0, 0);
        g_app.camRunning.store(false);
        if (shouldUninit) CoUninitialize();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g_app.frameMutex);
        g_app.camStatusText = L"Live — " + cam.ActiveCameraName();
    }

    FrameBGR frame;
    while (!g_app.camStopReq.load()) {
        if (!cam.ReadFrame(frame, 1000)) continue;

        ProfileStore snapshot;
        {
            std::lock_guard<std::mutex> lock(g_app.frameMutex);
            snapshot = g_app.profiles;
        }

        FrameDiagnostics diag = engine.AnalyzeFrame(
            frame, snapshot, g_app.config.matchThreshold, "");

        // Handle guided multi-pose enrollment
        if (g_app.enrolling.load()) {
            int cap = g_app.enrollCaptured.load();
            int target = g_app.enrollTargetSamples.load();
            auto now = std::chrono::steady_clock::now();
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_app.lastEnrollCapture).count();

            std::wstring hint;
            if (!diag.faceDetected) {
                hint = L"No face detected — look at the camera";
            } else if (diag.bestFace.w < 48.0f) {
                hint = L"Move slightly closer to the camera";
            } else if (diag.brightness < 12.0f) {
                hint = L"Too dark — add a bit more light";
            } else if (elapsed < 750) {
                hint = L"Good! Hold steady for next pose...";
            } else {
                std::vector<float> emb;
                if (engine.ExtractEmbedding(frame, diag.bestFace, emb)) {
                    g_app.enrollEmbeddings.push_back(std::move(emb));
                    cap++;
                    g_app.enrollCaptured.store(cap);
                    g_app.lastEnrollCapture = now;
                    hint = L"Captured pose " + std::to_wstring(cap) + L"/" + std::to_wstring(target) + L"!";

                    if (cap >= target) {
                        FaceProfile prof;
                        prof.id = std::to_string(std::time(nullptr));
                        prof.name = g_app.enrollName.empty() ? "Default" : g_app.enrollName;
                        prof.username = paths::WideToUtf8(g_app.userName);
                        prof.createdAt = NowIsoString();
                        prof.embeddings = std::move(g_app.enrollEmbeddings);
                        g_app.enrollEmbeddings.clear();

                        bool savedOk = false;
                        {
                            std::lock_guard<std::mutex> lock(g_app.frameMutex);
                            g_app.profiles.profiles.push_back(std::move(prof));
                            savedOk = g_app.profiles.Save(paths::ProfilesPath());
                            g_app.enrollPrompt = savedOk ? L"Enrollment complete!" : L"Failed to save profile file!";
                        }
                        g_app.config.enrolledUsername = paths::WideToUtf8(g_app.userName);
                        g_app.config.enrolledDomain = paths::WideToUtf8(g_app.userDomain);
                        g_app.config.enrolledSid = paths::WideToUtf8(g_app.userSid);
                        g_app.config.Save(paths::ConfigPath());

                        g_app.enrolling.store(false);
                        PostMessageW(g_app.hwnd, WM_APP_ENROLL_DONE, savedOk ? 1 : 0, 0);
                    } else {
                        std::lock_guard<std::mutex> lock(g_app.frameMutex);
                        g_app.enrollPrompt = PosePrompt(cap);
                    }
                } else {
                    hint = L"Could not extract face features — try centering";
                }
            }
            std::lock_guard<std::mutex> lock(g_app.frameMutex);
            g_app.enrollHint = hint;
        }

        {
            std::lock_guard<std::mutex> lock(g_app.frameMutex);
            g_app.latestFrame = frame;
            g_app.latestDiag = diag;
        }
        PostMessageW(g_app.hwnd, WM_APP_FRAME_READY, 0, 0);
    }

    cam.Close();
    g_app.camRunning.store(false);
    if (shouldUninit) CoUninitialize();
}

static void StartCamera() {
    if (g_app.camRunning.load()) return;
    StopCamera();
    g_app.camStopReq.store(false);
    g_app.camRunning.store(true);
    if (g_app.btnCamToggle) {
        SetWindowTextW(g_app.btnCamToggle, L"Stop Live Camera");
    }
    g_app.camThread = std::thread(CameraLoop);
}

static void SwitchTab(int tab) {
    g_app.activeTab = tab;
    for (int t = 0; t < 5; ++t) {
        int show = (t == tab) ? SW_SHOW : SW_HIDE;
        for (HWND h : g_app.tabCtrls[t]) {
            ShowWindow(h, show);
        }
    }
    if (tab == 1) RefreshProfilesList();
    if (tab == 3) SyncConfigToControls();
    InvalidateRect(g_app.hwnd, nullptr, TRUE);
}

static void RunScriptElevated(const std::wstring& scriptName) {
    std::wstring exeDir = paths::ModuleDir();
    std::wstring script = exeDir + L"\\..\\..\\scripts\\" + scriptName;
    if (!PathFileExistsW(script.c_str())) {
        script = exeDir + L"\\scripts\\" + scriptName;
    }
    if (!PathFileExistsW(script.c_str())) {
        SetStatusMsg(L"Script not found: " + scriptName);
        return;
    }
    std::wstring params = L"-NoProfile -ExecutionPolicy Bypass -File \"" + script + L"\"";
    HINSTANCE res = ShellExecuteW(g_app.hwnd, L"runas", L"powershell.exe", params.c_str(), nullptr, SW_SHOW);
    if (reinterpret_cast<INT_PTR>(res) <= 32) {
        SetStatusMsg(L"Elevation cancelled or failed.");
    } else {
        SetStatusMsg(L"Running " + scriptName + L" with Administrator privileges...");
    }
}

static void DrawCard(Gdiplus::Graphics& g, float x, float y, float w, float h, COLORREF fill = CLR_CARD) {
    Gdiplus::SolidBrush brush(Gdiplus::Color(255, GetRValue(fill), GetGValue(fill), GetBValue(fill)));
    Gdiplus::Pen border(Gdiplus::Color(255, 45, 53, 72), 1.0f);
    Gdiplus::GraphicsPath path;
    float r = 10.0f;
    path.AddArc(x, y, r * 2, r * 2, 180, 90);
    path.AddArc(x + w - r * 2, y, r * 2, r * 2, 270, 90);
    path.AddArc(x + w - r * 2, y + h - r * 2, r * 2, r * 2, 0, 90);
    path.AddArc(x, y + h - r * 2, r * 2, r * 2, 90, 90);
    path.CloseFigure();
    g.FillPath(&brush, &path);
    g.DrawPath(&border, &path);
}

static void PaintWindow(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);

    // Double-buffered paint to eliminate flicker
    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        // Background + sidebar
        Gdiplus::SolidBrush bgBrush(Gdiplus::Color(255, GetRValue(CLR_BG), GetGValue(CLR_BG), GetBValue(CLR_BG)));
        g.FillRectangle(&bgBrush, 0, 0, rc.right, rc.bottom);

        Gdiplus::SolidBrush sideBrush(Gdiplus::Color(255, GetRValue(CLR_SIDEBAR), GetGValue(CLR_SIDEBAR), GetBValue(CLR_SIDEBAR)));
        g.FillRectangle(&sideBrush, 0, 0, 210, rc.bottom);

        Gdiplus::Pen sepPen(Gdiplus::Color(255, 42, 49, 66), 1.0f);
        g.DrawLine(&sepPen, 210, 0, 210, rc.bottom);

        // Brand header
        Gdiplus::FontFamily ff(L"Segoe UI");
        Gdiplus::Font fBrand(&ff, 16, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fSmall(&ff, 11, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fHead(&ff, 22, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fBody(&ff, 13, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fBold(&ff, 13, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

        Gdiplus::SolidBrush bWhite(Gdiplus::Color(255, 240, 245, 255));
        Gdiplus::SolidBrush bMuted(Gdiplus::Color(255, 148, 163, 184));
        Gdiplus::SolidBrush bAccent(Gdiplus::Color(255, 56, 189, 248));
        Gdiplus::SolidBrush bGreen(Gdiplus::Color(255, 34, 197, 94));
        Gdiplus::SolidBrush bAmber(Gdiplus::Color(255, 245, 158, 11));
        Gdiplus::SolidBrush bRed(Gdiplus::Color(255, 239, 68, 68));

        g.DrawString(L"WinHowdy", -1, &fBrand, Gdiplus::PointF(22, 22), &bWhite);
        g.DrawString(L"RGB Face Unlock", -1, &fSmall, Gdiplus::PointF(22, 44), &bAccent);

        // Highlight active nav tab indicator
        float navY = 92.0f + g_app.activeTab * 44.0f;
        g.FillRectangle(&bAccent, 0.0f, navY + 6.0f, 4.0f, 26.0f);

        // Page titles
        const wchar_t* titles[] = {
            L"Dashboard & Live Test",
            L"Face Enrollment",
            L"Windows Sign-In Vault",
            L"Recognition Settings",
            L"System Setup & Status"
        };
        g.DrawString(titles[g_app.activeTab], -1, &fHead, Gdiplus::PointF(240, 22), &bWhite);

        // Status footer toast
        if (!g_app.statusMessage.empty()) {
            g.DrawString(g_app.statusMessage.c_str(), -1, &fSmall,
                         Gdiplus::PointF(240.0f, static_cast<float>(rc.bottom - 26)), &bAccent);
        }

        // Camera preview card shown on Dashboard (0) and Enroll (1)
        if (g_app.activeTab == 0 || g_app.activeTab == 1) {
            const float px = 240.0f, py = 68.0f, pw = 480.0f, ph = 360.0f;
            DrawCard(g, px, py, pw, ph);

            FrameBGR frame;
            FrameDiagnostics diag;
            std::wstring camStatus;
            {
                std::lock_guard<std::mutex> lock(g_app.frameMutex);
                frame = g_app.latestFrame;
                diag = g_app.latestDiag;
                camStatus = g_app.camStatusText;
            }

            if (!frame.empty()) {
                // Convert BGR24 -> RGB32 bitmap buffer (mirrored horizontally for natural preview)
                std::vector<BYTE> bgra(static_cast<size_t>(frame.width) * frame.height * 4);
                for (int y = 0; y < frame.height; ++y) {
                    const uint8_t* src = frame.data.data() + static_cast<size_t>(y) * frame.width * 3;
                    BYTE* dst = bgra.data() + static_cast<size_t>(y) * frame.width * 4;
                    for (int x = 0; x < frame.width; ++x) {
                        int mx = frame.width - 1 - x;
                        dst[x * 4 + 0] = src[mx * 3 + 0];
                        dst[x * 4 + 1] = src[mx * 3 + 1];
                        dst[x * 4 + 2] = src[mx * 3 + 2];
                        dst[x * 4 + 3] = 255;
                    }
                }
                Gdiplus::Bitmap bmp(frame.width, frame.height, frame.width * 4, PixelFormat32bppARGB, bgra.data());
                g.DrawImage(&bmp, px + 4, py + 4, pw - 8, ph - 8);

                // Draw face box & landmarks (mirrored coordinates)
                if (diag.faceDetected) {
                    float sx = (pw - 8) / static_cast<float>(frame.width);
                    float sy = (ph - 8) / static_cast<float>(frame.height);
                    float bx = px + 4 + (frame.width - (diag.bestFace.x + diag.bestFace.w)) * sx;
                    float by = py + 4 + diag.bestFace.y * sy;
                    float bw = diag.bestFace.w * sx;
                    float bh = diag.bestFace.h * sy;

                    Gdiplus::Color boxCol = diag.match.matched
                        ? Gdiplus::Color(255, 34, 197, 94)
                        : (g_app.enrolling.load()
                            ? Gdiplus::Color(255, 56, 189, 248)
                            : Gdiplus::Color(255, 245, 158, 11));
                    Gdiplus::Pen boxPen(boxCol, 2.5f);
                    g.DrawRectangle(&boxPen, bx, by, bw, bh);

                    Gdiplus::SolidBrush lmBrush(boxCol);
                    for (int k = 0; k < 5; ++k) {
                        float lx = px + 4 + (frame.width - diag.bestFace.landmarks[k * 2 + 0]) * sx;
                        float ly = py + 4 + diag.bestFace.landmarks[k * 2 + 1] * sy;
                        g.FillEllipse(&lmBrush, lx - 2.5f, ly - 2.5f, 5.0f, 5.0f);
                    }
                }
            } else {
                Gdiplus::StringFormat sf;
                sf.SetAlignment(Gdiplus::StringAlignmentCenter);
                sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
                g.DrawString(L"Click 'Start Live Camera' to preview", -1, &fBody,
                             Gdiplus::RectF(px, py, pw, ph), &sf, &bMuted);
            }

            // Telemetry bar below preview
            wchar_t tele[256]{};
            if (g_app.camRunning.load() && !frame.empty()) {
                swprintf_s(tele, L"%s  |  Detect: %.1f ms  |  Match: %.1f ms  |  Light: %.0f",
                           camStatus.c_str(), diag.detectMs, diag.embedMs, diag.brightness);
            } else {
                swprintf_s(tele, L"%s", camStatus.c_str());
            }
            g.DrawString(tele, -1, &fSmall, Gdiplus::PointF(px, py + ph + 8), &bMuted);

            // Dashboard right-hand status cards
            if (g_app.activeTab == 0) {
                float cx = 742.0f, cw = 290.0f;
                DrawCard(g, cx, 68.0f, cw, 110.0f);
                g.DrawString(L"LIVE RECOGNITION", -1, &fSmall, Gdiplus::PointF(cx + 16, 82), &bMuted);
                if (diag.faceDetected && diag.match.bestScore > -0.5f) {
                    wchar_t scoreStr[128]{};
                    swprintf_s(scoreStr, L"%s  (%.2f)",
                               diag.match.matched ? L"MATCHED" : L"NO MATCH",
                               diag.match.bestScore);
                    g.DrawString(scoreStr, -1, &fHead, Gdiplus::PointF(cx + 16, 102),
                                 diag.match.matched ? &bGreen : &bAmber);
                    std::wstring profStr = diag.match.bestProfileName.empty()
                        ? L"No matching profile"
                        : (L"Profile: " + paths::Utf8ToWide(diag.match.bestProfileName));
                    g.DrawString(profStr.c_str(), -1, &fBody, Gdiplus::PointF(cx + 16, 138), &bWhite);
                } else {
                    g.DrawString(diag.faceDetected ? L"No face enrolled" : L"Scanning...",
                                 -1, &fBold, Gdiplus::PointF(cx + 16, 108), &bWhite);
                }

                DrawCard(g, cx, 194.0f, cw, 190.0f);
                g.DrawString(L"SYSTEM READINESS", -1, &fSmall, Gdiplus::PointF(cx + 16, 208), &bMuted);

                bool cpInstalled = paths::IsCredentialProviderInstalled();
                bool hasVault = vault::HasCredential();
                size_t profCount = g_app.profiles.profiles.size();
                size_t embCount = g_app.profiles.TotalEmbeddings();

                g.DrawString(cpInstalled ? L"● Lock Screen Provider: Installed" : L"● Lock Screen Provider: Not installed",
                             -1, &fBody, Gdiplus::PointF(cx + 16, 238), cpInstalled ? &bGreen : &bAmber);
                g.DrawString(hasVault ? L"● Password Vault: Saved (DPAPI)" : L"● Password Vault: Missing",
                             -1, &fBody, Gdiplus::PointF(cx + 16, 268), hasVault ? &bGreen : &bAmber);

                wchar_t pLine[128]{};
                swprintf_s(pLine, L"● Face Profiles: %zu (%zu poses)", profCount, embCount);
                g.DrawString(pLine, -1, &fBody, Gdiplus::PointF(cx + 16, 298), profCount > 0 ? &bGreen : &bAmber);

                wchar_t uLine[128]{};
                swprintf_s(uLine, L"● User: %s", g_app.userName.empty() ? L"Unknown" : g_app.userName.c_str());
                g.DrawString(uLine, -1, &fBody, Gdiplus::PointF(cx + 16, 328), &bWhite);
            }

            // Enrollment prompt banner on tab 1
            if (g_app.activeTab == 1) {
                float cx = 742.0f, cw = 290.0f;
                DrawCard(g, cx, 68.0f, cw, 98.0f);
                g.DrawString(L"GUIDED CAPTURE", -1, &fSmall, Gdiplus::PointF(cx + 16, 78), &bMuted);
                if (g_app.enrolling.load()) {
                    std::wstring prompt, hint;
                    {
                        std::lock_guard<std::mutex> lock(g_app.frameMutex);
                        prompt = g_app.enrollPrompt;
                        hint = g_app.enrollHint;
                    }
                    int cap = g_app.enrollCaptured.load();
                    int target = g_app.enrollTargetSamples.load();
                    g.DrawString(prompt.c_str(), -1, &fBold,
                                 Gdiplus::RectF(cx + 16, 96, cw - 32, 24), nullptr, &bAccent);
                    g.DrawString(hint.c_str(), -1, &fSmall,
                                 Gdiplus::RectF(cx + 16, 120, cw - 32, 18), nullptr, &bWhite);

                    // Progress bar
                    float barX = cx + 16, barY = 144, barW = cw - 32, barH = 8;
                    Gdiplus::SolidBrush barBg(Gdiplus::Color(255, 45, 53, 72));
                    g.FillRectangle(&barBg, barX, barY, barW, barH);
                    if (target > 0) {
                        float pct = static_cast<float>(cap) / static_cast<float>(target);
                        if (pct > 1.0f) pct = 1.0f;
                        g.FillRectangle(&bGreen, barX, barY, barW * pct, barH);
                    }
                } else {
                    g.DrawString(L"Captures 5 poses automatically for fast, reliable unlocking from different angles.",
                                 -1, &fSmall, Gdiplus::RectF(cx + 16, 98, cw - 32, 48), nullptr, &bWhite);
                }
            }
        }

        if (g_app.activeTab == 2) {
            DrawCard(g, 240.0f, 68.0f, 580.0f, 290.0f);
            g.DrawString(L"SECURE DPAPI CREDENTIAL STORAGE", -1, &fSmall, Gdiplus::PointF(260, 86), &bMuted);
            std::wstring acct = L"Windows Account:  " + g_app.userDomain + L"\\" + g_app.userName;
            g.DrawString(acct.c_str(), -1, &fBold, Gdiplus::PointF(260, 114), &bWhite);

            bool hasVault = vault::HasCredential();
            g.DrawString(hasVault ? L"Vault Status: Encrypted credential saved" : L"Vault Status: No password saved yet",
                         -1, &fBody, Gdiplus::PointF(260, 144), hasVault ? &bGreen : &bAmber);

            g.DrawString(L"Your password is encrypted locally using Windows DPAPI (LocalMachine scope) and restricted to SYSTEM/Admins so WinHowdyCP.dll can unlock your PC even after a restart.",
                         -1, &fSmall, Gdiplus::RectF(260, 290, 540, 50), nullptr, &bMuted);
        }

        if (g_app.activeTab == 3) {
            DrawCard(g, 240.0f, 68.0f, 780.0f, 430.0f);
            g.DrawString(L"Camera:", -1, &fBody, Gdiplus::PointF(264, 246), &bWhite);
            g.DrawString(L"Match Threshold (higher = stricter):", -1, &fBody, Gdiplus::PointF(264, 294), &bWhite);
            g.DrawString(L"Scan Timeout (seconds):", -1, &fBody, Gdiplus::PointF(264, 344), &bWhite);
            g.DrawString(L"Confirm Frames:", -1, &fBody, Gdiplus::PointF(540, 344), &bWhite);
            g.DrawString(L"Anti-Spoof Liveness:", -1, &fBody, Gdiplus::PointF(264, 392), &bWhite);
            g.DrawString(L"Min Brightness (0-120):", -1, &fBody, Gdiplus::PointF(540, 392), &bWhite);
        }

        if (g_app.activeTab == 4) {
            DrawCard(g, 240.0f, 68.0f, 780.0f, 340.0f);
            bool cpInstalled = paths::IsCredentialProviderInstalled();
            g.DrawString(L"CREDENTIAL PROVIDER INTEGRATION", -1, &fSmall, Gdiplus::PointF(264, 86), &bMuted);
            g.DrawString(cpInstalled
                             ? L"Status: INSTALLED — WinHowdy runs automatically on Lock Screen & Sign-in Screen (including after restart)."
                             : L"Status: NOT INSTALLED — Click 'Install Lock & Sign-In Integration' below to enable automatic unlock.",
                         -1, &fBody, Gdiplus::RectF(264, 114, 730, 48), nullptr, cpInstalled ? &bGreen : &bAmber);

            g.DrawString(L"Architecture: Native C++ WinHowdyCP.dll loaded on-demand by Windows LogonUI.exe.\n"
                         L"Idle Memory: 0 MB when unlocked (no background daemon needed).\n"
                         L"Fallback Safety: Your normal Windows Password & PIN tiles always remain available.",
                         -1, &fSmall, Gdiplus::RectF(264, 174, 720, 70), nullptr, &bMuted);
        }
    }

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
    EndPaint(hwnd, &ps);
}

static void CreateUiControls(HWND hwnd) {
    g_app.hFontTitle = CreateFontW(22, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_app.hFontBody  = CreateFontW(15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_app.hFontBold  = CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

    // Sidebar navigation buttons
    const wchar_t* navNames[5] = { L"Dashboard", L"Enroll Face", L"Sign-In Vault", L"Settings", L"System Setup" };
    for (int i = 0; i < 5; ++i) {
        HWND b = MakeCtrl(L"BUTTON", navNames[i], BS_PUSHBUTTON, 14, 92 + i * 44, 182, 36,
                          hwnd, IDC_NAV_DASH + i, g_app.hFontBold);
        ShowWindow(b, SW_SHOW);
        g_app.navBtns.push_back(b);
    }

    // Tab 0: Dashboard
    g_app.btnCamToggle = MakeCtrl(L"BUTTON", L"Start Live Camera", BS_PUSHBUTTON, 240, 464, 190, 38,
                                  hwnd, IDC_BTN_CAM_TOGGLE, g_app.hFontBold);
    g_app.tabCtrls[0].push_back(g_app.btnCamToggle);

    // Tab 1: Enroll Face
    g_app.editProfileName = MakeCtrl(L"EDIT", L"Default", WS_BORDER | ES_AUTOHSCROLL, 742, 178, 290, 30,
                                     hwnd, IDC_EDIT_PROFILE_NAME, g_app.hFontBody);
    g_app.btnEnrollStart = MakeCtrl(L"BUTTON", L"Start 5-Pose Capture", BS_PUSHBUTTON, 742, 218, 290, 38,
                                    hwnd, IDC_BTN_ENROLL_START, g_app.hFontBold);
    g_app.listProfiles = MakeCtrl(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOTIFY, 742, 268, 290, 150,
                                  hwnd, IDC_LIST_PROFILES, g_app.hFontBody);
    g_app.btnDeleteProfile = MakeCtrl(L"BUTTON", L"Delete Selected Profile", BS_PUSHBUTTON, 742, 428, 290, 32,
                                      hwnd, IDC_BTN_DELETE_PROFILE, g_app.hFontBody);
    g_app.tabCtrls[1] = { g_app.editProfileName, g_app.btnEnrollStart, g_app.listProfiles, g_app.btnDeleteProfile };

    // Tab 2: Vault
    g_app.editPassword = MakeCtrl(L"EDIT", L"", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, 260, 184, 340, 32,
                                  hwnd, IDC_EDIT_PASSWORD, g_app.hFontBody);
    HWND btnSaveVault = MakeCtrl(L"BUTTON", L"Save Encrypted Password", BS_PUSHBUTTON, 260, 232, 210, 36,
                                 hwnd, IDC_BTN_SAVE_VAULT, g_app.hFontBold);
    HWND btnTestVault = MakeCtrl(L"BUTTON", L"Verify Vault", BS_PUSHBUTTON, 480, 232, 120, 36,
                                 hwnd, IDC_BTN_TEST_VAULT, g_app.hFontBody);
    HWND btnClearVault = MakeCtrl(L"BUTTON", L"Clear Vault", BS_PUSHBUTTON, 610, 232, 120, 36,
                                  hwnd, IDC_BTN_CLEAR_VAULT, g_app.hFontBody);
    g_app.tabCtrls[2] = { g_app.editPassword, btnSaveVault, btnTestVault, btnClearVault };

    // Tab 3: Settings
    g_app.chkEnabled   = MakeCtrl(L"BUTTON", L"Enable WinHowdy Face Unlock", BS_AUTOCHECKBOX, 264, 92, 300, 24, hwnd, IDC_CHK_ENABLED, g_app.hFontBody);
    g_app.chkLogon     = MakeCtrl(L"BUTTON", L"Run on Sign-in Screen (after restart)", BS_AUTOCHECKBOX, 264, 124, 320, 24, hwnd, IDC_CHK_LOGON, g_app.hFontBody);
    g_app.chkUnlock    = MakeCtrl(L"BUTTON", L"Run on Lock Screen", BS_AUTOCHECKBOX, 264, 156, 300, 24, hwnd, IDC_CHK_UNLOCK, g_app.hFontBody);
    g_app.chkAutoStart = MakeCtrl(L"BUTTON", L"Auto-search for face immediately", BS_AUTOCHECKBOX, 264, 188, 300, 24, hwnd, IDC_CHK_AUTOSTART, g_app.hFontBody);
    g_app.chkVerbose   = MakeCtrl(L"BUTTON", L"Enable verbose diagnostic log", BS_AUTOCHECKBOX, 590, 92, 280, 24, hwnd, IDC_CHK_VERBOSE, g_app.hFontBody);

    g_app.cmbCamera = MakeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 360, 242, 420, 160, hwnd, IDC_CMB_CAMERA, g_app.hFontBody);
    g_app.sldThreshold = MakeCtrl(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS, 510, 288, 220, 30, hwnd, IDC_SLD_THRESHOLD, g_app.hFontBody);
    SendMessageW(g_app.sldThreshold, TBM_SETRANGE, TRUE, MAKELPARAM(30, 75));
    g_app.lblThresholdVal = MakeCtrl(L"STATIC", L"0.42 (Balanced)", 0, 742, 294, 180, 24, hwnd, IDC_LBL_THRESHOLD_VAL, g_app.hFontBold);

    g_app.editTimeout = MakeCtrl(L"EDIT", L"6", WS_BORDER | ES_NUMBER, 444, 340, 70, 28, hwnd, IDC_EDIT_TIMEOUT, g_app.hFontBody);
    g_app.editConfirm = MakeCtrl(L"EDIT", L"2", WS_BORDER | ES_NUMBER, 690, 340, 70, 28, hwnd, IDC_EDIT_CONFIRM, g_app.hFontBody);
    g_app.cmbLiveness = MakeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 420, 388, 100, 140, hwnd, IDC_CMB_LIVENESS, g_app.hFontBody);
    SendMessageW(g_app.cmbLiveness, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Off"));
    SendMessageW(g_app.cmbLiveness, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Standard"));
    SendMessageW(g_app.cmbLiveness, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Strict"));
    g_app.editBrightness = MakeCtrl(L"EDIT", L"22", WS_BORDER | ES_NUMBER, 720, 388, 70, 28, hwnd, IDC_EDIT_BRIGHTNESS, g_app.hFontBody);

    HWND btnSaveSet = MakeCtrl(L"BUTTON", L"Save Settings", BS_PUSHBUTTON, 264, 442, 180, 38, hwnd, IDC_BTN_SAVE_SETTINGS, g_app.hFontBold);
    g_app.tabCtrls[3] = {
        g_app.chkEnabled, g_app.chkLogon, g_app.chkUnlock, g_app.chkAutoStart, g_app.chkVerbose,
        g_app.cmbCamera, g_app.sldThreshold, g_app.lblThresholdVal,
        g_app.editTimeout, g_app.editConfirm, g_app.cmbLiveness, g_app.editBrightness, btnSaveSet
    };

    // Tab 4: System Setup
    HWND btnInstall   = MakeCtrl(L"BUTTON", L"Install Lock & Sign-In Integration", BS_PUSHBUTTON, 264, 264, 270, 40, hwnd, IDC_BTN_INSTALL, g_app.hFontBold);
    HWND btnUninstall = MakeCtrl(L"BUTTON", L"Uninstall Integration", BS_PUSHBUTTON, 548, 264, 190, 40, hwnd, IDC_BTN_UNINSTALL, g_app.hFontBody);
    HWND btnLockNow   = MakeCtrl(L"BUTTON", L"Lock PC Now to Test", BS_PUSHBUTTON, 264, 322, 190, 36, hwnd, IDC_BTN_LOCK_NOW, g_app.hFontBody);
    HWND btnOpenLogs  = MakeCtrl(L"BUTTON", L"Open Log File", BS_PUSHBUTTON, 468, 322, 140, 36, hwnd, IDC_BTN_OPEN_LOGS, g_app.hFontBody);
    HWND btnOpenData  = MakeCtrl(L"BUTTON", L"Open Data Folder", BS_PUSHBUTTON, 622, 322, 150, 36, hwnd, IDC_BTN_OPEN_DATA, g_app.hFontBody);
    g_app.tabCtrls[4] = { btnInstall, btnUninstall, btnLockNow, btnOpenLogs, btnOpenData };

    SyncConfigToControls();
    RefreshProfilesList();
    SwitchTab(0);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        SetDarkTitleBar(hwnd);
        CreateUiControls(hwnd);
        return 0;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, CLR_TEXT);
        SetBkColor(hdc, CLR_CARD);
        return reinterpret_cast<LRESULT>(g_app.hBrushCard);
    }

    case WM_HSCROLL:
        if (reinterpret_cast<HWND>(lParam) == g_app.sldThreshold) {
            int pos = static_cast<int>(SendMessageW(g_app.sldThreshold, TBM_GETPOS, 0, 0));
            wchar_t thBuf[64]{};
            swprintf_s(thBuf, L"%.2f (%s)", pos / 100.0f,
                       pos >= 50 ? L"Strict" : (pos >= 40 ? L"Balanced" : L"Relaxed"));
            SetWindowTextW(g_app.lblThresholdVal, thBuf);
        }
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id >= IDC_NAV_DASH && id <= IDC_NAV_SETUP) {
            SwitchTab(id - IDC_NAV_DASH);
            return 0;
        }
        switch (id) {
        case IDC_BTN_CAM_TOGGLE:
            if (g_app.camRunning.load()) StopCamera();
            else StartCamera();
            break;

        case IDC_BTN_ENROLL_START: {
            wchar_t nameBuf[128]{};
            GetWindowTextW(g_app.editProfileName, nameBuf, 128);
            g_app.enrollName = paths::WideToUtf8(nameBuf);
            if (g_app.enrollName.empty()) g_app.enrollName = "Default";
            g_app.enrollEmbeddings.clear();
            g_app.enrollCaptured.store(0);
            g_app.enrollTargetSamples.store(5);
            {
                std::lock_guard<std::mutex> lock(g_app.frameMutex);
                g_app.enrollPrompt = PosePrompt(0);
                g_app.enrollHint = L"Starting camera...";
            }
            g_app.lastEnrollCapture = std::chrono::steady_clock::now() - std::chrono::seconds(2);
            g_app.enrolling.store(true);
            SetWindowTextW(g_app.btnEnrollStart, L"Capturing 0/5...");
            if (!g_app.camRunning.load()) StartCamera();
            SetStatusMsg(L"Enrollment started — follow the pose prompts!");
            break;
        }

        case IDC_BTN_DELETE_PROFILE: {
            int sel = static_cast<int>(SendMessageW(g_app.listProfiles, LB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(g_app.profiles.profiles.size())) {
                std::lock_guard<std::mutex> lock(g_app.frameMutex);
                g_app.profiles.profiles.erase(g_app.profiles.profiles.begin() + sel);
                g_app.profiles.Save(paths::ProfilesPath());
                RefreshProfilesList();
                SetStatusMsg(L"Profile deleted.");
            }
            break;
        }

        case IDC_BTN_SAVE_VAULT: {
            wchar_t pwd[256]{};
            GetWindowTextW(g_app.editPassword, pwd, 256);
            std::wstring err;
            if (vault::SaveCredential(g_app.userDomain, g_app.userName, pwd, &err)) {
                g_app.config.enrolledUsername = paths::WideToUtf8(g_app.userName);
                g_app.config.enrolledDomain = paths::WideToUtf8(g_app.userDomain);
                g_app.config.enrolledSid = paths::WideToUtf8(g_app.userSid);
                g_app.config.Save(paths::ConfigPath());
                SetStatusMsg(L"Windows password encrypted & saved to DPAPI vault.");
            } else {
                SetStatusMsg(err.empty() ? L"Failed to save password." : err);
            }
            SecureZeroMemory(pwd, sizeof(pwd));
            SetWindowTextW(g_app.editPassword, L"");
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        }

        case IDC_BTN_TEST_VAULT: {
            vault::StoredCredential cred;
            std::wstring err;
            if (vault::LoadCredential(cred, &err)) {
                SecureZeroMemory(cred.password.data(), cred.password.size() * sizeof(wchar_t));
                SetStatusMsg(L"Vault OK — decrypted cleanly for " + cred.domain + L"\\" + cred.username);
            } else {
                SetStatusMsg(err.empty() ? L"Vault check failed." : err);
            }
            break;
        }

        case IDC_BTN_CLEAR_VAULT:
            vault::ClearCredential();
            SetStatusMsg(L"Vault cleared.");
            InvalidateRect(hwnd, nullptr, FALSE);
            break;

        case IDC_BTN_SAVE_SETTINGS: {
            g_app.config.enabled = (SendMessageW(g_app.chkEnabled, BM_GETCHECK, 0, 0) == BST_CHECKED);
            g_app.config.enableOnLogon = (SendMessageW(g_app.chkLogon, BM_GETCHECK, 0, 0) == BST_CHECKED);
            g_app.config.enableOnUnlock = (SendMessageW(g_app.chkUnlock, BM_GETCHECK, 0, 0) == BST_CHECKED);
            g_app.config.autoStartScan = (SendMessageW(g_app.chkAutoStart, BM_GETCHECK, 0, 0) == BST_CHECKED);
            g_app.config.verboseLogging = (SendMessageW(g_app.chkVerbose, BM_GETCHECK, 0, 0) == BST_CHECKED);

            int camSel = static_cast<int>(SendMessageW(g_app.cmbCamera, CB_GETCURSEL, 0, 0));
            if (camSel >= 0 && camSel < static_cast<int>(g_app.cameras.size())) {
                g_app.config.cameraIndex = camSel;
                g_app.config.preferredCameraId = paths::WideToUtf8(g_app.cameras[camSel].symbolicLink);
            }
            g_app.config.matchThreshold = SendMessageW(g_app.sldThreshold, TBM_GETPOS, 0, 0) / 100.0f;

            wchar_t numBuf[32]{};
            GetWindowTextW(g_app.editTimeout, numBuf, 32);
            g_app.config.scanTimeoutSec = _wtoi(numBuf);
            GetWindowTextW(g_app.editConfirm, numBuf, 32);
            g_app.config.confirmFrames = _wtoi(numBuf);
            GetWindowTextW(g_app.editBrightness, numBuf, 32);
            g_app.config.minBrightness = _wtoi(numBuf);
            g_app.config.livenessMode = static_cast<LivenessMode>(
                SendMessageW(g_app.cmbLiveness, CB_GETCURSEL, 0, 0));

            log::SetVerbose(g_app.config.verboseLogging);
            if (g_app.config.Save(paths::ConfigPath())) {
                SetStatusMsg(L"Settings saved to ProgramData\\WinHowdy\\config.json.");
            } else {
                SetStatusMsg(L"Failed to save settings.");
            }
            break;
        }

        case IDC_BTN_INSTALL:
            RunScriptElevated(L"Install.ps1");
            break;
        case IDC_BTN_UNINSTALL:
            RunScriptElevated(L"Uninstall.ps1");
            break;
        case IDC_BTN_LOCK_NOW:
            LockWorkStation();
            break;
        case IDC_BTN_OPEN_LOGS:
            ShellExecuteW(hwnd, L"open", paths::LogPath().c_str(), nullptr, nullptr, SW_SHOW);
            break;
        case IDC_BTN_OPEN_DATA:
            paths::EnsureDataDir();
            ShellExecuteW(hwnd, L"open", paths::DataDir().c_str(), nullptr, nullptr, SW_SHOW);
            break;
        }
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_APP_FRAME_READY: {
        // Only invalidate the camera preview + telemetry / status card rects (zero flicker on controls!)
        if (g_app.activeTab == 0 || g_app.activeTab == 1) {
            RECT rPrev{ 238, 66, 724, 456 };
            InvalidateRect(hwnd, &rPrev, FALSE);
            if (g_app.activeTab == 0) {
                RECT rCard{ 740, 66, 1036, 182 };
                InvalidateRect(hwnd, &rCard, FALSE);
            } else if (g_app.activeTab == 1) {
                RECT rBanner{ 740, 66, 1036, 170 };
                InvalidateRect(hwnd, &rBanner, FALSE);
                if (g_app.enrolling.load()) {
                    static int s_lastBtnCap = -1;
                    int curCap = g_app.enrollCaptured.load();
                    if (curCap != s_lastBtnCap) {
                        s_lastBtnCap = curCap;
                        wchar_t btnTxt[64]{};
                        swprintf_s(btnTxt, L"Capturing %d/%d...",
                                   curCap, g_app.enrollTargetSamples.load());
                        SetWindowTextW(g_app.btnEnrollStart, btnTxt);
                    }
                }
            }
        }
        return 0;
    }

    case WM_APP_STATUS:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_APP_ENROLL_DONE: {
        SetWindowTextW(g_app.btnEnrollStart, L"Start 5-Pose Capture");
        RefreshProfilesList();
        if (wParam == 1) {
            SetStatusMsg(L"Face profile enrolled and saved successfully!");
        } else {
            SetStatusMsg(L"Error: Could not save profile to C:\\ProgramData\\WinHowdy\\profiles.json");
        }
        RECT rAll{ 238, 66, 1040, 560 };
        InvalidateRect(hwnd, &rAll, FALSE);
        return 0;
    }

    case WM_PAINT:
        PaintWindow(hwnd);
        return 0;

    case WM_DESTROY:
        StopCamera();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);

    ULONG_PTR gdiToken = 0;
    Gdiplus::GdiplusStartupInput gdiIn;
    Gdiplus::GdiplusStartup(&gdiToken, &gdiIn, nullptr);

    paths::EnsureDataDir();
    g_app.config.Load(paths::ConfigPath());
    g_app.profiles.Load(paths::ProfilesPath());
    g_app.cameras = CameraCapture::EnumerateCameras();
    vault::GetCurrentUserIdentity(g_app.userDomain, g_app.userName, g_app.userSid);

    g_app.hBrushBg = CreateSolidBrush(CLR_BG);
    g_app.hBrushSidebar = CreateSolidBrush(CLR_SIDEBAR);
    g_app.hBrushCard = CreateSolidBrush(CLR_CARD);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = g_app.hBrushBg;
    wc.lpszClassName = L"WinHowdyUIClass";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"WinHowdy — Windows RGB Face Unlock",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 1080, 600,
        nullptr, nullptr, hInstance, nullptr);
    g_app.hwnd = hwnd;

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Gdiplus::GdiplusShutdown(gdiToken);
    DeleteObject(g_app.hBrushBg);
    DeleteObject(g_app.hBrushSidebar);
    DeleteObject(g_app.hBrushCard);
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}
