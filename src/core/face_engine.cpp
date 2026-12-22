#include "face_engine.hpp"
#include "logger.hpp"
#include <onnxruntime_cxx_api.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <numeric>
#include <unordered_map>

namespace winhowdy {

static constexpr int kRecInputSize = 112;

// Standard 5-point ArcFace/SFace destination landmarks for 112x112 crop
static constexpr float kDstLandmarks[5][2] = {
    { 38.2946f, 51.6963f }, // right eye
    { 73.5318f, 51.5014f }, // left eye
    { 56.0252f, 71.7366f }, // nose tip
    { 41.5493f, 92.3655f }, // right mouth corner
    { 70.7299f, 92.2041f }  // left mouth corner
};

struct FaceEngine::Impl {
    Ort::Env env{ ORT_LOGGING_LEVEL_ERROR, "WinHowdy" };
    std::unique_ptr<Ort::Session> detSession;
    std::unique_ptr<Ort::Session> recSession;
    Ort::MemoryInfo memInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    int detInputW = 640;
    int detInputH = 640;

    std::string detInputName;
    std::vector<std::string> detOutputNames;
    std::vector<const char*> detOutputNamePtrs;

    std::string recInputName;
    std::string recOutputName;

    // Reusable scratch buffers (zero per-frame heap churn!)
    std::vector<float> detInputBuf;
    std::vector<float> recInputBuf;
};

FaceEngine::FaceEngine() : m_impl(new Impl()) {}

FaceEngine::~FaceEngine() {
    delete m_impl;
    m_impl = nullptr;
}

bool FaceEngine::Initialize(const std::wstring& yunetModelPath,
                            const std::wstring& sfaceModelPath,
                            std::wstring* errorOut) {
    m_initialized = false;
    try {
        Ort::SessionOptions opts;
        opts.SetIntraOpNumThreads(2);
        opts.SetInterOpNumThreads(1);
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        opts.DisableCpuMemArena(); // keeps RSS memory very low

        m_impl->detSession = std::make_unique<Ort::Session>(m_impl->env, yunetModelPath.c_str(), opts);
        m_impl->recSession = std::make_unique<Ort::Session>(m_impl->env, sfaceModelPath.c_str(), opts);

        Ort::AllocatorWithDefaultOptions alloc;

        // Query detector IO names & shapes dynamically
    if (errorOut) errorOut->clear();
        {
            auto inName = m_impl->detSession->GetInputNameAllocated(0, alloc);
            m_impl->detInputName = inName.get();

            auto inShapeDef = m_impl->detSession->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
            if (inShapeDef.size() == 4) {
                if (inShapeDef[2] > 0) m_impl->detInputH = static_cast<int>(inShapeDef[2]);
                if (inShapeDef[3] > 0) m_impl->detInputW = static_cast<int>(inShapeDef[3]);
            }

            size_t outCount = m_impl->detSession->GetOutputCount();
            m_impl->detOutputNames.clear();
            m_impl->detOutputNamePtrs.clear();
            m_impl->detOutputNames.reserve(outCount);
            for (size_t i = 0; i < outCount; ++i) {
                auto oName = m_impl->detSession->GetOutputNameAllocated(i, alloc);
                m_impl->detOutputNames.emplace_back(oName.get());
            }
            for (const auto& s : m_impl->detOutputNames) {
                m_impl->detOutputNamePtrs.push_back(s.c_str());
            }
        }

        // Query recognizer IO names dynamically
        {
            auto inName = m_impl->recSession->GetInputNameAllocated(0, alloc);
            m_impl->recInputName = inName.get();
            auto outName = m_impl->recSession->GetOutputNameAllocated(0, alloc);
            m_impl->recOutputName = outName.get();
        }

        m_impl->detInputBuf.resize(static_cast<size_t>(3) * m_impl->detInputH * m_impl->detInputW, 0.0f);
        m_impl->recInputBuf.resize(static_cast<size_t>(3) * kRecInputSize * kRecInputSize, 0.0f);

        m_initialized = true;
        log::Info("FaceEngine initialized (YuNet + SFace ONNX)");
        return true;
    } catch (const Ort::Exception& e) {
        std::string msg = std::string("ONNX init failed: ") + e.what();
        log::Error(msg);
        if (errorOut) *errorOut = std::wstring(msg.begin(), msg.end());
        return false;
    } catch (const std::exception& e) {
        std::string msg = std::string("FaceEngine init failed: ") + e.what();
        log::Error(msg);
        if (errorOut) *errorOut = std::wstring(msg.begin(), msg.end());
        return false;
    }
}

static float ComputeIoU(const DetectedFace& a, const DetectedFace& b) {
    float x1 = std::max(a.x, b.x);
    float y1 = std::max(a.y, b.y);
    float x2 = std::min(a.x + a.w, b.x + b.w);
    float y2 = std::min(a.y + a.h, b.y + b.h);
    float interW = std::max(0.0f, x2 - x1);
    float interH = std::max(0.0f, y2 - y1);
    float inter = interW * interH;
    float unionArea = a.w * a.h + b.w * b.h - inter;
    return (unionArea > 0.0f) ? (inter / unionArea) : 0.0f;
}

static std::vector<DetectedFace> NonMaxSuppression(std::vector<DetectedFace>& faces, float iouThreshold) {
    std::sort(faces.begin(), faces.end(),
              [](const DetectedFace& a, const DetectedFace& b) { return a.score > b.score; });

    std::vector<DetectedFace> kept;
    std::vector<bool> suppressed(faces.size(), false);
    for (size_t i = 0; i < faces.size(); ++i) {
        if (suppressed[i]) continue;
        kept.push_back(faces[i]);
        for (size_t j = i + 1; j < faces.size(); ++j) {
            if (!suppressed[j] && ComputeIoU(faces[i], faces[j]) > iouThreshold) {
                suppressed[j] = true;
            }
        }
    }
    return kept;
}

std::vector<DetectedFace> FaceEngine::Detect(const FrameBGR& frame,
                                             float scoreThreshold,
                                             float nmsThreshold) {
    std::vector<DetectedFace> candidates;
    if (!m_initialized || frame.empty()) return candidates;

    const int detW = m_impl->detInputW;
    const int detH = m_impl->detInputH;

    // Aspect-preserving resize into detW x detH top-left letterbox (zero distortion)
    const float scale = std::min(
        static_cast<float>(detW) / static_cast<float>(frame.width),
        static_cast<float>(detH) / static_cast<float>(frame.height));
    const int resizedW = std::max(1, std::min(detW, static_cast<int>(std::round(frame.width * scale))));
    const int resizedH = std::max(1, std::min(detH, static_cast<int>(std::round(frame.height * scale))));

    std::fill(m_impl->detInputBuf.begin(), m_impl->detInputBuf.end(), 0.0f);
    const size_t planeSize = static_cast<size_t>(detW) * detH;

    // Bilinear resize into BGR float32 NCHW [0..255]
    const float invScaleX = static_cast<float>(frame.width) / static_cast<float>(resizedW);
    const float invScaleY = static_cast<float>(frame.height) / static_cast<float>(resizedH);

    for (int y = 0; y < resizedH; ++y) {
        float fy = (y + 0.5f) * invScaleY - 0.5f;
        int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, frame.height - 1);
        int y1 = std::min(y0 + 1, frame.height - 1);
        float wy = std::clamp(fy - y0, 0.0f, 1.0f);

        for (int x = 0; x < resizedW; ++x) {
            float fx = (x + 0.5f) * invScaleX - 0.5f;
            int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, frame.width - 1);
            int x1 = std::min(x0 + 1, frame.width - 1);
            float wx = std::clamp(fx - x0, 0.0f, 1.0f);

            const uint8_t* p00 = &frame.data[(static_cast<size_t>(y0) * frame.width + x0) * 3];
            const uint8_t* p01 = &frame.data[(static_cast<size_t>(y0) * frame.width + x1) * 3];
            const uint8_t* p10 = &frame.data[(static_cast<size_t>(y1) * frame.width + x0) * 3];
            const uint8_t* p11 = &frame.data[(static_cast<size_t>(y1) * frame.width + x1) * 3];

            const size_t dstIdx = static_cast<size_t>(y) * detW + x;
            for (int c = 0; c < 3; ++c) {
                float top = p00[c] * (1.0f - wx) + p01[c] * wx;
                float bot = p10[c] * (1.0f - wx) + p11[c] * wx;
                m_impl->detInputBuf[planeSize * c + dstIdx] = top * (1.0f - wy) + bot * wy;
            }
        }
    }

    try {
        std::array<int64_t, 4> inShape{ 1, 3, detH, detW };
        Ort::Value inTensor = Ort::Value::CreateTensor<float>(
            m_impl->memInfo, m_impl->detInputBuf.data(), m_impl->detInputBuf.size(),
            inShape.data(), inShape.size());

        const char* inNames[] = { m_impl->detInputName.c_str() };
        auto outputs = m_impl->detSession->Run(
            Ort::RunOptions{ nullptr },
            inNames, &inTensor, 1,
            m_impl->detOutputNamePtrs.data(), m_impl->detOutputNamePtrs.size());

        // Map outputs by name so ordering differences never break decoding
        std::unordered_map<std::string, const float*> outMap;
        for (size_t i = 0; i < outputs.size(); ++i) {
            outMap[m_impl->detOutputNames[i]] = outputs[i].GetTensorData<float>();
        }

        const int strides[3] = { 8, 16, 32 };
        for (int sIdx = 0; sIdx < 3; ++sIdx) {
            const int stride = strides[sIdx];
            const std::string sStr = std::to_string(stride);
            auto itCls = outMap.find("cls_" + sStr);
            auto itObj = outMap.find("obj_" + sStr);
            auto itBox = outMap.find("bbox_" + sStr);
            auto itKps = outMap.find("kps_" + sStr);
            if (itCls == outMap.end() || itObj == outMap.end() ||
                itBox == outMap.end() || itKps == outMap.end()) {
                continue;
            }

            const float* cls = itCls->second;
            const float* obj = itObj->second;
            const float* box = itBox->second;
            const float* kps = itKps->second;

            const int cols = detW / stride;
            const int rows = detH / stride;

            for (int r = 0; r < rows; ++r) {
                for (int c = 0; c < cols; ++c) {
                    const int idx = r * cols + c;
                    float clsScore = std::clamp(cls[idx], 0.0f, 1.0f);
                    float objScore = std::clamp(obj[idx], 0.0f, 1.0f);
                    float score = std::sqrt(clsScore * objScore);
                    if (score < scoreThreshold) continue;

                    float cx = (c + box[idx * 4 + 0]) * stride;
                    float cy = (r + box[idx * 4 + 1]) * stride;
                    float bw = std::exp(box[idx * 4 + 2]) * stride;
                    float bh = std::exp(box[idx * 4 + 3]) * stride;

                    DetectedFace face;
                    face.x = (cx - bw * 0.5f) / scale;
                    face.y = (cy - bh * 0.5f) / scale;
                    face.w = bw / scale;
                    face.h = bh / scale;
                    face.score = score;

                    for (int k = 0; k < 5; ++k) {
                        face.landmarks[k * 2 + 0] = ((c + kps[idx * 10 + k * 2 + 0]) * stride) / scale;
                        face.landmarks[k * 2 + 1] = ((r + kps[idx * 10 + k * 2 + 1]) * stride) / scale;
                    }

                    // Reject degenerate boxes
                    if (face.w >= 24.0f && face.h >= 24.0f) {
                        candidates.push_back(face);
                    }
                }
            }
        }
    } catch (const Ort::Exception& e) {
        log::Error(std::string("YuNet inference failed: ") + e.what());
        return {};
    }

    return NonMaxSuppression(candidates, nmsThreshold);
}

bool FaceEngine::DetectBestFace(const FrameBGR& frame,
                                DetectedFace& outFace,
                                float scoreThreshold) {
    auto faces = Detect(frame, scoreThreshold, 0.30f);
    if (faces.empty()) return false;

    // Pick largest prominent face (area * score)
    auto best = std::max_element(faces.begin(), faces.end(),
        [](const DetectedFace& a, const DetectedFace& b) {
            return (a.w * a.h * a.score) < (b.w * b.h * b.score);
        });
    outFace = *best;
    return true;
}

// Closed-form 2D similarity transform (Umeyama) mapping src (5 pts) -> dst (5 pts):
// dst_x = a * src_x - b * src_y + tx
// dst_y = b * src_x + a * src_y + ty
static bool ComputeSimilarityTransform(const float src[5][2],
                                       const float dst[5][2],
                                       float& a, float& b, float& tx, float& ty) {
    float meanSrcX = 0, meanSrcY = 0;
    float meanDstX = 0, meanDstY = 0;
    for (int i = 0; i < 5; ++i) {
        meanSrcX += src[i][0];
        meanSrcY += src[i][1];
        meanDstX += dst[i][0];
        meanDstY += dst[i][1];
    }
    meanSrcX *= 0.2f; meanSrcY *= 0.2f;
    meanDstX *= 0.2f; meanDstY *= 0.2f;

    float numA = 0, numB = 0, den = 0;
    for (int i = 0; i < 5; ++i) {
        float sx = src[i][0] - meanSrcX;
        float sy = src[i][1] - meanSrcY;
        float dx = dst[i][0] - meanDstX;
        float dy = dst[i][1] - meanDstY;
        numA += sx * dx + sy * dy;
        numB += sx * dy - sy * dx;
        den  += sx * sx + sy * sy;
    }
    if (den < 1e-6f) return false;
    a = numA / den;
    b = numB / den;
    tx = meanDstX - (a * meanSrcX - b * meanSrcY);
    ty = meanDstY - (b * meanSrcX + a * meanSrcY);
    return true;
}

bool FaceEngine::ExtractEmbedding(const FrameBGR& frame,
                                  const DetectedFace& face,
                                  std::vector<float>& outEmbedding) {
    if (!m_initialized || frame.empty()) return false;

    float srcPts[5][2];
    for (int i = 0; i < 5; ++i) {
        srcPts[i][0] = face.landmarks[i * 2 + 0];
        srcPts[i][1] = face.landmarks[i * 2 + 1];
    }

    float a = 1, b = 0, tx = 0, ty = 0;
    if (!ComputeSimilarityTransform(srcPts, kDstLandmarks, a, b, tx, ty)) {
        return false;
    }

    // Invert 2D similarity transform to sample src pixels for each dst pixel in 112x112
    const float det = a * a + b * b;
    if (det < 1e-6f) return false;
    const float invDet = 1.0f / det;

    const size_t planeSize = static_cast<size_t>(kRecInputSize) * kRecInputSize;
    for (int dy = 0; dy < kRecInputSize; ++dy) {
        for (int dx = 0; dx < kRecInputSize; ++dx) {
            float rx = dx - tx;
            float ry = dy - ty;
            float sx = ( a * rx + b * ry) * invDet;
            float sy = (-b * rx + a * ry) * invDet;

            int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, frame.width - 1);
            int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, frame.height - 1);
            int x1 = std::min(x0 + 1, frame.width - 1);
            int y1 = std::min(y0 + 1, frame.height - 1);
            float wx = std::clamp(sx - x0, 0.0f, 1.0f);
            float wy = std::clamp(sy - y0, 0.0f, 1.0f);

            const uint8_t* p00 = &frame.data[(static_cast<size_t>(y0) * frame.width + x0) * 3];
            const uint8_t* p01 = &frame.data[(static_cast<size_t>(y0) * frame.width + x1) * 3];
            const uint8_t* p10 = &frame.data[(static_cast<size_t>(y1) * frame.width + x0) * 3];
            const uint8_t* p11 = &frame.data[(static_cast<size_t>(y1) * frame.width + x1) * 3];

            const size_t dstIdx = static_cast<size_t>(dy) * kRecInputSize + dx;
            // SFace expects raw BGR [0..255] NCHW
            for (int c = 0; c < 3; ++c) {
                float top = p00[c] * (1.0f - wx) + p01[c] * wx;
                float bot = p10[c] * (1.0f - wx) + p11[c] * wx;
                m_impl->recInputBuf[planeSize * c + dstIdx] = top * (1.0f - wy) + bot * wy;
            }
        }
    }

    try {
        std::array<int64_t, 4> inShape{ 1, 3, kRecInputSize, kRecInputSize };
        Ort::Value inTensor = Ort::Value::CreateTensor<float>(
            m_impl->memInfo, m_impl->recInputBuf.data(), m_impl->recInputBuf.size(),
            inShape.data(), inShape.size());

        const char* inNames[] = { m_impl->recInputName.c_str() };
        const char* outNames[] = { m_impl->recOutputName.c_str() };
        auto outputs = m_impl->recSession->Run(
            Ort::RunOptions{ nullptr },
            inNames, &inTensor, 1,
            outNames, 1);

        auto shape = outputs[0].GetTensorTypeAndShapeInfo().GetShape();
        size_t dim = 1;
        for (auto d : shape) {
            if (d > 0) dim *= static_cast<size_t>(d);
        }
        if (dim == 0 || dim > 2048) return false;

        const float* raw = outputs[0].GetTensorData<float>();
        outEmbedding.assign(raw, raw + dim);

        // L2-normalize embedding
        double normSq = 0.0;
        for (float v : outEmbedding) normSq += static_cast<double>(v) * v;
        if (normSq < 1e-8) return false;
        float invNorm = static_cast<float>(1.0 / std::sqrt(normSq));
        for (float& v : outEmbedding) v *= invNorm;
        return true;
    } catch (const Ort::Exception& e) {
        log::Error(std::string("SFace inference failed: ") + e.what());
        return false;
    }
}

float FaceEngine::CosineSimilarity(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.empty() || a.size() != b.size()) return -1.0f;
    double dot = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += static_cast<double>(a[i]) * static_cast<double>(b[i]);
    }
    return static_cast<float>(std::clamp(dot, -1.0, 1.0));
}

MatchResult FaceEngine::MatchAgainstStore(const std::vector<float>& embedding,
                                          const ProfileStore& store,
                                          float threshold,
                                          const std::string& usernameFilter) {
    MatchResult res;
    for (const auto& p : store.profiles) {
        if (!usernameFilter.empty() && !p.username.empty() && _stricmp(p.username.c_str(), usernameFilter.c_str()) != 0) {
            continue;
        }
        for (const auto& ref : p.embeddings) {
            float score = CosineSimilarity(embedding, ref);
            if (score > res.bestScore) {
                res.bestScore = score;
                res.bestProfileName = p.name;
                res.bestProfileId = p.id;
            }
        }
    }
    res.matched = (res.bestScore >= threshold);
    return res;
}

float FaceEngine::ComputeBrightness(const FrameBGR& frame) {
    if (frame.empty()) return 0.0f;
    // Strided sample for near-zero CPU cost
    double sum = 0.0;
    size_t count = 0;
    const int step = 4;
    for (int y = 0; y < frame.height; y += step) {
        const uint8_t* row = frame.data.data() + static_cast<size_t>(y) * frame.width * 3;
        for (int x = 0; x < frame.width; x += step) {
            float b = row[x * 3 + 0];
            float g = row[x * 3 + 1];
            float r = row[x * 3 + 2];
            sum += 0.114f * b + 0.587f * g + 0.299f * r;
            ++count;
        }
    }
    return count > 0 ? static_cast<float>(sum / count) : 0.0f;
}

float FaceEngine::ComputeFaceMotionDelta(const FrameBGR& prev,
                                         const FrameBGR& curr,
                                         const DetectedFace& face) {
    if (prev.empty() || curr.empty() || prev.width != curr.width || prev.height != curr.height) {
        return 0.0f;
    }
    int x0 = std::clamp(static_cast<int>(face.x), 0, curr.width - 1);
    int y0 = std::clamp(static_cast<int>(face.y), 0, curr.height - 1);
    int x1 = std::clamp(static_cast<int>(face.x + face.w), 0, curr.width - 1);
    int y1 = std::clamp(static_cast<int>(face.y + face.h), 0, curr.height - 1);
    if (x1 <= x0 + 4 || y1 <= y0 + 4) return 0.0f;

    double diffSum = 0.0;
    size_t count = 0;
    for (int y = y0; y < y1; y += 2) {
        const uint8_t* rPrev = prev.data.data() + static_cast<size_t>(y) * prev.width * 3;
        const uint8_t* rCurr = curr.data.data() + static_cast<size_t>(y) * curr.width * 3;
        for (int x = x0; x < x1; x += 2) {
            int db = std::abs(int(rCurr[x * 3 + 0]) - int(rPrev[x * 3 + 0]));
            int dg = std::abs(int(rCurr[x * 3 + 1]) - int(rPrev[x * 3 + 1]));
            int dr = std::abs(int(rCurr[x * 3 + 2]) - int(rPrev[x * 3 + 2]));
            diffSum += (db + dg + dr) / (3.0 * 255.0);
            ++count;
        }
    }
    return count > 0 ? static_cast<float>(diffSum / count) : 0.0f;
}

float FaceEngine::ComputeFaceSharpness(const FrameBGR& frame, const DetectedFace& face) {
    if (frame.empty()) return 0.0f;
    int x0 = std::clamp(static_cast<int>(face.x), 1, frame.width - 2);
    int y0 = std::clamp(static_cast<int>(face.y), 1, frame.height - 2);
    int x1 = std::clamp(static_cast<int>(face.x + face.w), 1, frame.width - 2);
    int y1 = std::clamp(static_cast<int>(face.y + face.h), 1, frame.height - 2);
    if (x1 <= x0 + 4 || y1 <= y0 + 4) return 0.0f;

    double gradSum = 0.0;
    size_t count = 0;
    for (int y = y0; y < y1; y += 2) {
        for (int x = x0; x < x1; x += 2) {
            const uint8_t* c  = &frame.data[(static_cast<size_t>(y) * frame.width + x) * 3];
            const uint8_t* rx = &frame.data[(static_cast<size_t>(y) * frame.width + x + 1) * 3];
            const uint8_t* dy = &frame.data[(static_cast<size_t>(y + 1) * frame.width + x) * 3];
            int gx = std::abs(int(rx[1]) - int(c[1]));
            int gy = std::abs(int(dy[1]) - int(c[1]));
            gradSum += (gx + gy);
            ++count;
        }
    }
    return count > 0 ? static_cast<float>(gradSum / count) : 0.0f;
}

std::string FaceEngine::DebugYuNetOnFrame(const FrameBGR& frame) {
    if (!m_initialized || frame.empty()) return "not initialized or empty frame";
    std::string out;
    auto inType = m_impl->detSession->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo();
    auto inShapeDef = inType.GetShape();
    out += "Input '" + m_impl->detInputName + "' shape=[";
    for (size_t i = 0; i < inShapeDef.size(); ++i) {
        out += std::to_string(inShapeDef[i]) + (i + 1 < inShapeDef.size() ? "," : "");
    }
    out += "]\n";

    const int detW = m_impl->detInputW;
    const int detH = m_impl->detInputH;
    // Run on frame (same preprocessing as Detect)
    const float scale = std::min(
        static_cast<float>(detW) / static_cast<float>(frame.width),
        static_cast<float>(detH) / static_cast<float>(frame.height));
    const int resizedW = std::max(1, std::min(detW, static_cast<int>(std::round(frame.width * scale))));
    const int resizedH = std::max(1, std::min(detH, static_cast<int>(std::round(frame.height * scale))));
    std::fill(m_impl->detInputBuf.begin(), m_impl->detInputBuf.end(), 0.0f);
    const size_t planeSize = static_cast<size_t>(detW) * detH;
    const float invScaleX = static_cast<float>(frame.width) / static_cast<float>(resizedW);
    const float invScaleY = static_cast<float>(frame.height) / static_cast<float>(resizedH);
    for (int y = 0; y < resizedH; ++y) {
        int sy = std::clamp(static_cast<int>(y * invScaleY), 0, frame.height - 1);
        for (int x = 0; x < resizedW; ++x) {
            int sx = std::clamp(static_cast<int>(x * invScaleX), 0, frame.width - 1);
            const uint8_t* p = &frame.data[(static_cast<size_t>(sy) * frame.width + sx) * 3];
            size_t di = static_cast<size_t>(y) * detW + x;
            m_impl->detInputBuf[planeSize * 0 + di] = p[0];
            m_impl->detInputBuf[planeSize * 1 + di] = p[1];
            m_impl->detInputBuf[planeSize * 2 + di] = p[2];
        }
    }

    try {
        std::array<int64_t, 4> inShape{ 1, 3, detH, detW };
        Ort::Value inTensor = Ort::Value::CreateTensor<float>(
            m_impl->memInfo, m_impl->detInputBuf.data(), m_impl->detInputBuf.size(),
            inShape.data(), inShape.size());
        const char* inNames[] = { m_impl->detInputName.c_str() };
        auto outputs = m_impl->detSession->Run(
            Ort::RunOptions{ nullptr },
            inNames, &inTensor, 1,
            m_impl->detOutputNamePtrs.data(), m_impl->detOutputNamePtrs.size());
        for (size_t i = 0; i < outputs.size(); ++i) {
            auto info = outputs[i].GetTensorTypeAndShapeInfo();
            auto sh = info.GetShape();
            const float* d = outputs[i].GetTensorData<float>();
            size_t cnt = info.GetElementCount();
            float mn = d[0], mx = d[0];
            for (size_t k = 1; k < cnt; ++k) {
                mn = std::min(mn, d[k]);
                mx = std::max(mx, d[k]);
            }
            out += "  out '" + m_impl->detOutputNames[i] + "' shape=[";
            for (size_t j = 0; j < sh.size(); ++j) {
                out += std::to_string(sh[j]) + (j + 1 < sh.size() ? "," : "");
            }
            out += "] min=" + std::to_string(mn) + " max=" + std::to_string(mx) + "\n";
        }
    } catch (const std::exception& e) {
        out += std::string("EXCEPTION: ") + e.what() + "\n";
    }
    return out;
}

FrameDiagnostics FaceEngine::AnalyzeFrame(const FrameBGR& frame,
                                          const ProfileStore& store,
                                          float threshold,
                                          const std::string& usernameFilter) {
    FrameDiagnostics diag;
    diag.brightness = ComputeBrightness(frame);

    auto t0 = std::chrono::steady_clock::now();
    diag.faceDetected = DetectBestFace(frame, diag.bestFace, 0.45f);
    auto t1 = std::chrono::steady_clock::now();
    diag.detectMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

    if (diag.faceDetected) {
        diag.faceSharpness = ComputeFaceSharpness(frame, diag.bestFace);
        if (!store.profiles.empty()) {
            std::vector<float> emb;
            auto t2 = std::chrono::steady_clock::now();
            if (ExtractEmbedding(frame, diag.bestFace, emb)) {
                diag.match = MatchAgainstStore(emb, store, threshold, usernameFilter);
            }
            auto t3 = std::chrono::steady_clock::now();
            diag.embedMs = std::chrono::duration<double, std::milli>(t3 - t2).count();
        }
    }
    return diag;
}

} // namespace winhowdy
