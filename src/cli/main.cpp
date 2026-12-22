#include <windows.h>
#include <objbase.h>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "../core/camera.hpp"
#include "../core/config.hpp"
#include "../core/face_engine.hpp"
#include "../core/paths.hpp"
#include "../core/vault.hpp"

using namespace winhowdy;

static void PrintStatus() {
    AppConfig cfg;
    ProfileStore store;
    cfg.Load(paths::ConfigPath());
    store.Load(paths::ProfilesPath());

    std::wstring dom, usr, sid;
    vault::GetCurrentUserIdentity(dom, usr, sid);

    wprintf(L"WinHowdy Status\n");
    wprintf(L"  User:                 %s\\%s\n", dom.c_str(), usr.c_str());
    wprintf(L"  SID:                  %s\n", sid.c_str());
    wprintf(L"  CP Installed:         %s\n", paths::IsCredentialProviderInstalled() ? L"YES" : L"NO");
    wprintf(L"  Vault Password Saved: %s\n", vault::HasCredential() ? L"YES" : L"NO");
    wprintf(L"  Enrolled Profiles:    %zu (%zu poses)\n", store.profiles.size(), store.TotalEmbeddings());
    wprintf(L"  YuNet Model:          %s\n", paths::YuNetModelPath().c_str());
    wprintf(L"  SFace Model:          %s\n", paths::SFaceModelPath().c_str());
    wprintf(L"  Data Dir:             %s\n", paths::DataDir().c_str());
}

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::wstring cmd = (argc > 1) ? argv[1] : L"--status";

    if (cmd == L"--status") {
        PrintStatus();
    } else if (cmd == L"--list-cameras") {
        auto cams = CameraCapture::EnumerateCameras();
        wprintf(L"Found %zu camera(s):\n", cams.size());
        for (const auto& c : cams) {
            wprintf(L"  [%d] %s\n", c.index, c.friendlyName.c_str());
        }
    } else if (cmd == L"--test-engine") {
        FaceEngine engine;
        std::wstring err;
        auto t0 = std::chrono::steady_clock::now();
        if (!engine.Initialize(paths::YuNetModelPath(), paths::SFaceModelPath(), &err)) {
            wprintf(L"ERROR: %s\n", err.c_str());
            CoUninitialize();
            return 1;
        }
        auto t1 = std::chrono::steady_clock::now();
        double loadMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        wprintf(L"ONNX FaceEngine loaded cleanly in %.1f ms (YuNet + SFace).\n", loadMs);
    } else if (cmd == L"--test-camera") {
        CameraCapture cam;
        std::wstring err;
        auto t0 = std::chrono::steady_clock::now();
        if (!cam.Open(0, "", 640, 480, &err)) {
            wprintf(L"ERROR: %s\n", err.c_str());
            CoUninitialize();
            return 1;
        }
        FrameBGR frame;
        bool ok = cam.ReadFrame(frame, 2000);
        auto t1 = std::chrono::steady_clock::now();
        double openAndFrameMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        cam.Close();
        if (!ok) {
            wprintf(L"ERROR: Failed to read frame.\n");
            CoUninitialize();
            return 1;
        }
        float bright = FaceEngine::ComputeBrightness(frame);
        wprintf(L"Camera '%s' OK: %dx%d frame in %.1f ms (brightness=%.1f).\n",
                cam.ActiveCameraName().c_str(), frame.width, frame.height, openAndFrameMs, bright);

        FaceEngine engine;
        if (engine.Initialize(paths::YuNetModelPath(), paths::SFaceModelPath(), &err)) {
            auto d0 = std::chrono::steady_clock::now();
            DetectedFace face;
            bool found = engine.DetectBestFace(frame, face, 0.55f);
            auto d1 = std::chrono::steady_clock::now();
            double detMs = std::chrono::duration<double, std::milli>(d1 - d0).count();
            if (found) {
                std::vector<float> emb;
                auto e0 = std::chrono::steady_clock::now();
                bool embOk = engine.ExtractEmbedding(frame, face, emb);
                auto e1 = std::chrono::steady_clock::now();
                double embMs = std::chrono::duration<double, std::milli>(e1 - e0).count();
                wprintf(L"  Face detected (score=%.2f, box=%.0fx%.0f) in %.1f ms | Embedding (%zu-d, ok=%d) in %.1f ms\n",
                        face.score, face.w, face.h, detMs, emb.size(), embOk ? 1 : 0, embMs);
            } else {
                wprintf(L"  No face in frame (detect took %.1f ms)\n", detMs);
            }
        }
    } else if (cmd == L"--debug-yunet") {
        CameraCapture cam;
        std::wstring err;
        if (!cam.Open(0, "", 640, 480, &err)) {
            wprintf(L"CAM ERROR: %s\n", err.c_str());
            CoUninitialize();
            return 1;
        }
        FrameBGR frame;
        cam.ReadFrame(frame, 2000);
        cam.Close();
        FaceEngine engine;
        engine.Initialize(paths::YuNetModelPath(), paths::SFaceModelPath(), &err);
        std::string dump = engine.DebugYuNetOnFrame(frame);
        printf("Frame %dx%d\n%s\n", frame.width, frame.height, dump.c_str());
    } else {
        wprintf(L"Usage: WinHowdyCLI [--status | --list-cameras | --test-engine | --test-camera | --debug-yunet]\n");
    }

    CoUninitialize();
    return 0;
}
