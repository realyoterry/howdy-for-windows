#include "models.h"

#include <onnxruntime_cxx_api.h>
#ifdef HOWDY_DIRECTML
#include <dml_provider_factory.h>
#endif

#include <cmath>
#include <filesystem>

#include "log.h"
#include "win_util.h"

namespace howdy {

namespace {

Ort::Env& OrtEnvInstance() {
  static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "howdy");
  return env;
}

struct Net {
  Ort::Session session{nullptr};
  std::vector<std::string> inNames, outNames;
  std::vector<const char*> inPtrs, outPtrs;
  std::vector<int64_t> inShape;  // may contain -1 for dynamic axes

  bool init(const std::wstring& path, bool directml, std::string& err) {
    try {
      Ort::SessionOptions so;
      so.SetIntraOpNumThreads(2);
      so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
      if (directml) {
#ifdef HOWDY_DIRECTML
        so.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
        so.DisableMemPattern();
        Ort::ThrowOnError(OrtSessionOptionsAppendExecutionProvider_DML(so, 0));
#else
        HLOG_WARN("use_directml=1 but this build has no DirectML support; using CPU");
#endif
      }
      session = Ort::Session(OrtEnvInstance(), path.c_str(), so);
      if (session.GetInputCount() != 1 || session.GetOutputCount() == 0) {
        err = "model must have one input and at least one output";
        session = Ort::Session{nullptr};
        return false;
      }
      Ort::AllocatorWithDefaultOptions alloc;
      for (size_t i = 0; i < session.GetInputCount(); ++i) inNames.emplace_back(session.GetInputNameAllocated(i, alloc).get());
      for (size_t i = 0; i < session.GetOutputCount(); ++i) outNames.emplace_back(session.GetOutputNameAllocated(i, alloc).get());
      if (session.GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        err = "model input must contain float tensors";
        session = Ort::Session{nullptr};
        return false;
      }
      for (size_t i = 0; i < session.GetOutputCount(); ++i) {
        if (session.GetOutputTypeInfo(i).GetTensorTypeAndShapeInfo().GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
          err = "model outputs must contain float tensors";
          session = Ort::Session{nullptr};
          return false;
        }
      }
      for (auto& s : inNames) inPtrs.push_back(s.c_str());
      for (auto& s : outNames) outPtrs.push_back(s.c_str());
      inShape = session.GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
      return true;
    } catch (const Ort::Exception& e) {
      err = e.what();
      return false;
    }
  }

  std::vector<Ort::Value> run(std::vector<float>& data, const std::vector<int64_t>& shape) {
    Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value in = Ort::Value::CreateTensor<float>(mem, data.data(), data.size(), shape.data(), shape.size());
    return session.Run(Ort::RunOptions{nullptr}, inPtrs.data(), &in, 1, outPtrs.data(), outPtrs.size());
  }

  int outputIndex(const std::string& name) const {
    for (size_t i = 0; i < outNames.size(); ++i) if (outNames[i] == name) return int(i);
    return -1;
  }
};

float Clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }

}  // namespace

// ---------------- YuNet detector ----------------
struct Detector::Impl {
  Net net;
  int W = 320, H = 320;
};
Detector::Detector() : p_(new Impl) {}
Detector::~Detector() = default;
bool Detector::loaded() const { return p_ && p_->net.session; }

bool Detector::load(const std::wstring& path, int detectSize, bool dml, std::string& err) {
  if (!p_->net.init(path, dml, err)) return false;
  const auto& s = p_->net.inShape;  // expected [1,3,H,W]
  if (s.size() != 4) { err = "unexpected detector input rank"; return false; }
  if (detectSize < 32 || detectSize > 2048 || s[2] > 2048 || s[3] > 2048) {
    err = "detector input dimensions are out of range";
    return false;
  }
  p_->H = s[2] > 0 ? int(s[2]) : (detectSize / 32) * 32;
  p_->W = s[3] > 0 ? int(s[3]) : (detectSize / 32) * 32;
  if (p_->H < 32 || p_->W < 32 || p_->H % 32 || p_->W % 32) {
    err = "detector input dimensions must be positive multiples of 32";
    return false;
  }
  for (int stride : {8, 16, 32})
    for (const char* k : {"cls_", "obj_", "bbox_", "kps_"})
      if (p_->net.outputIndex(std::string(k) + std::to_string(stride)) < 0) {
        err = std::string("detector output missing: ") + k + std::to_string(stride) + " (expecting OpenCV-zoo YuNet)";
        return false;
      }
  return true;
}

std::vector<Box> Detector::detect(const Image& img, float thr) const {
  std::vector<Box> boxes;
  if (img.empty() || !loaded()) return boxes;
  try {
    float scale = 1.f;
    Image lb = letterbox(img, p_->W, p_->H, scale);
    std::vector<float> in;
    toNCHW(lb, in, /*rgb=*/false);  // YuNet takes BGR 0..255
    auto outs = p_->net.run(in, {1, 3, p_->H, p_->W});
    for (int stride : {8, 16, 32}) {
      auto outputIndex = [&](const char* k) {
        return p_->net.outputIndex(std::string(k) + std::to_string(stride));
      };
      int clsIdx = outputIndex("cls_"), objIdx = outputIndex("obj_");
      int bbIdx = outputIndex("bbox_"), kpsIdx = outputIndex("kps_");
      int cols = p_->W / stride, rows = p_->H / stride;
      size_t anchors = size_t(cols) * size_t(rows);
      if (clsIdx < 0 || objIdx < 0 || bbIdx < 0 || kpsIdx < 0 ||
          size_t(std::max({clsIdx, objIdx, bbIdx, kpsIdx})) >= outs.size() ||
          outs[clsIdx].GetTensorTypeAndShapeInfo().GetElementCount() < anchors ||
          outs[objIdx].GetTensorTypeAndShapeInfo().GetElementCount() < anchors ||
          outs[bbIdx].GetTensorTypeAndShapeInfo().GetElementCount() < anchors * 4 ||
          outs[kpsIdx].GetTensorTypeAndShapeInfo().GetElementCount() < anchors * 10) {
        HLOG_ERROR("detector: model output dimensions are invalid");
        return {};
      }
      const float *cls = outs[clsIdx].GetTensorData<float>(), *obj = outs[objIdx].GetTensorData<float>();
      const float *bb = outs[bbIdx].GetTensorData<float>(), *kps = outs[kpsIdx].GetTensorData<float>();
      for (int r = 0; r < rows; ++r)
        for (int c = 0; c < cols; ++c) {
          int idx = r * cols + c;
          if (!std::isfinite(cls[idx]) || !std::isfinite(obj[idx])) continue;
          float score = std::sqrt(Clamp01(cls[idx]) * Clamp01(obj[idx]));
          if (score < thr) continue;
          if (!std::isfinite(bb[idx * 4]) || !std::isfinite(bb[idx * 4 + 1]) ||
              !std::isfinite(bb[idx * 4 + 2]) || !std::isfinite(bb[idx * 4 + 3])) continue;
          float cx = (c + bb[idx * 4 + 0]) * stride, cy = (r + bb[idx * 4 + 1]) * stride;
          float w = std::exp(bb[idx * 4 + 2]) * stride, h = std::exp(bb[idx * 4 + 3]) * stride;
          if (!std::isfinite(w) || !std::isfinite(h)) continue;
          Box b;
          b.score = score;
          b.x1 = (cx - w / 2) / scale; b.y1 = (cy - h / 2) / scale;
          b.x2 = (cx + w / 2) / scale; b.y2 = (cy + h / 2) / scale;
          float maxX = float(img.w) * 4.f, maxY = float(img.h) * 4.f;
          bool valid = std::isfinite(b.x1) && std::isfinite(b.y1) && std::isfinite(b.x2) && std::isfinite(b.y2) &&
                       std::isfinite(b.w()) && std::isfinite(b.h()) && std::fabs(b.x1) <= maxX &&
                       std::fabs(b.x2) <= maxX && std::fabs(b.y1) <= maxY && std::fabs(b.y2) <= maxY;
          for (int n = 0; n < 5; ++n) {
            float x = kps[idx * 10 + 2 * n], y = kps[idx * 10 + 2 * n + 1];
            if (!std::isfinite(x) || !std::isfinite(y)) { valid = false; break; }
            b.lm[2 * n] = (x + c) * stride / scale;
            b.lm[2 * n + 1] = (y + r) * stride / scale;
            if (!std::isfinite(b.lm[2 * n]) || !std::isfinite(b.lm[2 * n + 1]) ||
                std::fabs(b.lm[2 * n]) > maxX || std::fabs(b.lm[2 * n + 1]) > maxY) {
              valid = false;
              break;
            }
          }
          if (!valid || b.w() <= 0.f || b.h() <= 0.f) continue;
          boxes.push_back(b);
        }
    }
  } catch (const Ort::Exception& e) {
    HLOG_ERROR("detector: %s", e.what());
    return {};
  }
  return nms(std::move(boxes), 0.3f);
}

// ---------------- SFace embedder ----------------
struct Embedder::Impl { Net net; };
Embedder::Embedder() : p_(new Impl) {}
Embedder::~Embedder() = default;
bool Embedder::loaded() const { return p_ && p_->net.session; }
bool Embedder::load(const std::wstring& path, bool dml, std::string& err) { return p_->net.init(path, dml, err); }

bool Embedder::embed(const Image& img, const Box& face, std::vector<float>& out) const {
  if (img.empty() || !loaded()) return false;
  try {
    float maxCoord = float(std::max(img.w, img.h)) * 4.f;
    for (float v : face.lm) if (!std::isfinite(v) || std::fabs(v) > maxCoord) return false;
    Similarity sim = estimateSimilarity(face.lm, kAlignTemplate);
    Image aligned = warpSimilarity(img, sim, 112, 112);
    std::vector<float> in;
    toNCHW(aligned, in, /*rgb=*/true);  // SFace takes RGB 0..255, no mean/std
    auto outs = p_->net.run(in, {1, 3, 112, 112});
    if (outs.empty()) return false;
    size_t n = outs[0].GetTensorTypeAndShapeInfo().GetElementCount();
    if (n == 0 || n > 1024) return false;
    const float* d = outs[0].GetTensorData<float>();
    out.assign(d, d + n);
    for (float v : out) if (!std::isfinite(v)) { out.clear(); return false; }
    l2normalize(out);
    return true;
  } catch (const Ort::Exception& e) {
    HLOG_ERROR("embedder: %s", e.what());
    return false;
  }
}

// ---------------- MiniFASNet anti-spoof ----------------
struct Liveness::Impl { Net net; };
Liveness::Liveness() : p_(new Impl) {}
Liveness::~Liveness() = default;
bool Liveness::loaded() const { return p_ && p_->net.session; }
bool Liveness::load(const std::wstring& path, bool dml, std::string& err) { return p_->net.init(path, dml, err); }

bool Liveness::realScore(const Image& img, const Box& face, float& real) const {
  if (img.empty() || !loaded()) return false;
  try {
    // Silent-Face-Anti-Spoofing crop: face box expanded by `scale` around its centre, kept in-frame.
    const float kScale = 2.7f;  // MiniFASNetV2
    float bw = face.w(), bh = face.h();
    if (!std::isfinite(bw) || !std::isfinite(bh) || bw <= 0.f || bh <= 0.f) return false;
    float s = std::min({(img.h - 1.f) / bh, (img.w - 1.f) / bw, kScale});
    float nw = bw * s, nh = bh * s;
    float cx = face.x1 + bw / 2, cy = face.y1 + bh / 2;
    float l = cx - nw / 2, t = cy - nh / 2, r = cx + nw / 2, b = cy + nh / 2;
    if (l < 0) { r -= l; l = 0; }
    if (t < 0) { b -= t; t = 0; }
    if (r > img.w - 1) { l -= r - (img.w - 1); r = img.w - 1.f; }
    if (b > img.h - 1) { t -= b - (img.h - 1); b = img.h - 1.f; }
    Image crop = cropResize(img, std::max(0.f, l), std::max(0.f, t), r, b, 80, 80);
    std::vector<float> in;
    toNCHW(crop, in, /*rgb=*/false);  // BGR 0..255 as in the reference implementation
    auto outs = p_->net.run(in, {1, 3, 80, 80});
    if (outs.empty()) return false;
    size_t n = outs[0].GetTensorTypeAndShapeInfo().GetElementCount();
    if (n < 2) return false;
    std::vector<float> p(outs[0].GetTensorData<float>(), outs[0].GetTensorData<float>() + n);
    float sum = 0;
    bool probs = true;
    for (float v : p) {
      if (!std::isfinite(v)) return false;
      sum += v;
      if (v < 0.f || v > 1.f) probs = false;
    }
    if (!(probs && std::fabs(sum - 1.f) < 1e-3f)) softmax(p.data(), int(p.size()));  // model may already end in softmax
    real = p[1];  // class 1 = real face
    return true;
  } catch (const Ort::Exception& e) {
    HLOG_ERROR("liveness: %s", e.what());
    return false;
  }
}

// ---------------- Models ----------------
static std::wstring ModelDir(const Config& cfg) {
  if (!cfg.model_dir.empty()) return win::Widen(cfg.model_dir);
  return (win::ExeDir() / L"models").wstring();
}

std::string Models::Key(const Config& c) {
  return ModelDir(c).empty() ? "" : win::Narrow(ModelDir(c)) + "|" + std::to_string(c.detect_size) + "|" +
                                        std::to_string(c.use_directml) + "|" + c.liveness_mode;
}

bool Models::load(const Config& cfg, std::string& err) {
  std::filesystem::path dir = ModelDir(cfg);
  bool dml = cfg.use_directml != 0;
  if (!det.load((dir / L"face_detection_yunet_2023mar.onnx").wstring(), cfg.detect_size, dml, err)) {
    err = "detector: " + err;
    return false;
  }
  if (!emb.load((dir / L"face_recognition_sface_2021dec.onnx").wstring(), dml, err)) {
    err = "embedder: " + err;
    return false;
  }
  if (cfg.liveness_mode == "model" || cfg.liveness_mode == "both") {
    if (!live.load((dir / L"minifasnet_v2.onnx").wstring(), dml, err)) {
      err = "anti-spoof model: " + err;
      return false;
    }
  }
  return true;
}

bool Models::largestFace(const Image& img, Box& out) const {
  auto faces = det.detect(img);
  if (faces.empty()) return false;
  out = *std::max_element(faces.begin(), faces.end(), [](const Box& a, const Box& b) { return a.area() < b.area(); });
  return true;
}

}  // namespace howdy
