#pragma once
#include "camera.hpp"
#include "config.hpp"
#include <array>
#include <string>
#include <vector>

namespace winhowdy {

struct DetectedFace {
    float x = 0, y = 0, w = 0, h = 0;
    float score = 0;
    // 5 landmarks: [re_x, re_y, le_x, le_y, nt_x, nt_y, rcm_x, rcm_y, lcm_x, lcm_y]
    std::array<float, 10> landmarks{};
};

struct MatchResult {
    bool matched = false;
    float bestScore = -1.0f;
    std::string bestProfileName;
    std::string bestProfileId;
};

struct FrameDiagnostics {
    bool faceDetected = false;
    DetectedFace bestFace{};
    float brightness = 0.0f;      // 0..255 average luminance inside frame
    float faceSharpness = 0.0f;   // lightweight gradient variance metric
    double detectMs = 0.0;
    double embedMs = 0.0;
    MatchResult match{};
};

class FaceEngine {
public:
    FaceEngine();
    ~FaceEngine();

    FaceEngine(const FaceEngine&) = delete;
    FaceEngine& operator=(const FaceEngine&) = delete;

    // Loads YuNet & SFace ONNX models with low-memory CPU execution provider settings.
    bool Initialize(const std::wstring& yunetModelPath,
                    const std::wstring& sfaceModelPath,
                    std::wstring* errorOut = nullptr);

    bool IsInitialized() const { return m_initialized; }

    // Detects faces in BGR frame (fast 320x320 letterboxed YuNet inference).
    std::vector<DetectedFace> Detect(const FrameBGR& frame,
                                     float scoreThreshold = 0.60f,
                                     float nmsThreshold = 0.30f);

    // Returns largest/most prominent face, or false if none detected.
    bool DetectBestFace(const FrameBGR& frame,
                        DetectedFace& outFace,
                        float scoreThreshold = 0.60f);

    // Aligns face using 5-point similarity transform (112x112) and extracts L2-normalized 128-d embedding.
    bool ExtractEmbedding(const FrameBGR& frame,
                          const DetectedFace& face,
                          std::vector<float>& outEmbedding);

    // Computes cosine similarity between two L2-normalized embeddings (-1..1).
    static float CosineSimilarity(const std::vector<float>& a, const std::vector<float>& b);

    // Matches embedding against all profiles in store (optionally filtered by username).
    static MatchResult MatchAgainstStore(const std::vector<float>& embedding,
                                         const ProfileStore& store,
                                         float threshold,
                                         const std::string& usernameFilter = "");

    // Computes average luminance (0..255) of frame.
    static float ComputeBrightness(const FrameBGR& frame);

    // Lightweight anti-spoof frame-to-frame motion delta inside the face box.
    // Returns normalized mean absolute difference (0..1).
    static float ComputeFaceMotionDelta(const FrameBGR& prev,
                                        const FrameBGR& curr,
                                        const DetectedFace& face);

    // Computes lightweight sharpness (mean gradient magnitude) inside face box.
    static float ComputeFaceSharpness(const FrameBGR& frame, const DetectedFace& face);

    // Full single-frame pipeline for UI live preview & verification.
    FrameDiagnostics AnalyzeFrame(const FrameBGR& frame,
                                  const ProfileStore& store,
                                  float threshold,
                                  const std::string& usernameFilter = "");

    // Diagnostic dump of YuNet input/output names, shapes, and max scores.
    std::string DebugYuNetOnFrame(const FrameBGR& frame);

private:
    struct Impl;
    Impl* m_impl = nullptr;
    bool m_initialized = false;
};

} // namespace winhowdy
