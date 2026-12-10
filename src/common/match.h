#pragma once
// Portable numeric helpers: cosine matching, 5-point similarity alignment, NMS, softmax and
// a (deliberately weak) landmark micro-movement liveness heuristic.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <deque>
#include <vector>

namespace howdy {

struct Box {
  float x1 = 0, y1 = 0, x2 = 0, y2 = 0, score = 0;
  float lm[10] = {0};  // right-eye, left-eye, nose, right-mouth, left-mouth (x,y pairs; image coords)
  float w() const { return x2 - x1; }
  float h() const { return y2 - y1; }
  float area() const { return std::max(0.f, w()) * std::max(0.f, h()); }
};

// Standard ArcFace/SFace 112x112 alignment template.
constexpr float kAlignTemplate[10] = {38.2946f, 51.6963f, 73.5318f, 51.5014f, 56.0252f,
                                      71.7366f, 41.5493f, 92.3655f, 70.7299f, 92.2041f};

// 2D similarity: [x';y'] = [[a,-b],[b,a]] [x;y] + [tx;ty]
struct Similarity {
  float a = 1, b = 0, tx = 0, ty = 0;
  void apply(float x, float y, float& ox, float& oy) const {
    ox = a * x - b * y + tx;
    oy = b * x + a * y + ty;
  }
  void applyInverse(float x, float y, float& ox, float& oy) const {
    float det = a * a + b * b;
    if (det < 1e-12f) { ox = x; oy = y; return; }
    float dx = x - tx, dy = y - ty;
    ox = (a * dx + b * dy) / det;
    oy = (-b * dx + a * dy) / det;
  }
};

// Least-squares similarity (rotation+uniform scale+translation, no reflection) src -> dst.
inline Similarity estimateSimilarity(const float* src, const float* dst, int n = 5) {
  double msx = 0, msy = 0, mdx = 0, mdy = 0;
  for (int i = 0; i < n; ++i) { msx += src[2 * i]; msy += src[2 * i + 1]; mdx += dst[2 * i]; mdy += dst[2 * i + 1]; }
  msx /= n; msy /= n; mdx /= n; mdy /= n;
  double na = 0, nb = 0, den = 0;
  for (int i = 0; i < n; ++i) {
    double sx = src[2 * i] - msx, sy = src[2 * i + 1] - msy;
    double dx = dst[2 * i] - mdx, dy = dst[2 * i + 1] - mdy;
    na += sx * dx + sy * dy;
    nb += sx * dy - sy * dx;
    den += sx * sx + sy * sy;
  }
  Similarity s;
  if (den < 1e-9) { s.tx = float(mdx - msx); s.ty = float(mdy - msy); return s; }
  double a = na / den, b = nb / den;
  s.a = float(a);
  s.b = float(b);
  s.tx = float(mdx - (a * msx - b * msy));
  s.ty = float(mdy - (b * msx + a * msy));
  return s;
}

inline void l2normalize(std::vector<float>& v) {
  double s = 0;
  for (float x : v) s += double(x) * x;
  if (s < 1e-12) return;
  float inv = float(1.0 / std::sqrt(s));
  for (float& x : v) x *= inv;
}

inline float cosine(const std::vector<float>& a, const std::vector<float>& b) {
  if (a.size() != b.size() || a.empty()) return -1.f;
  double dot = 0, na = 0, nb = 0;
  for (size_t i = 0; i < a.size(); ++i) { dot += double(a[i]) * b[i]; na += double(a[i]) * a[i]; nb += double(b[i]) * b[i]; }
  if (na < 1e-12 || nb < 1e-12) return -1.f;
  return float(dot / std::sqrt(na * nb));
}

inline float iou(const Box& a, const Box& b) {
  float ix1 = std::max(a.x1, b.x1), iy1 = std::max(a.y1, b.y1);
  float ix2 = std::min(a.x2, b.x2), iy2 = std::min(a.y2, b.y2);
  float iw = std::max(0.f, ix2 - ix1), ih = std::max(0.f, iy2 - iy1);
  float inter = iw * ih;
  float uni = a.area() + b.area() - inter;
  return uni <= 0 ? 0.f : inter / uni;
}

inline std::vector<Box> nms(std::vector<Box> boxes, float iouThr) {
  std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.score > b.score; });
  std::vector<Box> keep;
  for (const Box& b : boxes) {
    bool ok = true;
    for (const Box& k : keep) if (iou(b, k) > iouThr) { ok = false; break; }
    if (ok) keep.push_back(b);
  }
  return keep;
}

inline void softmax(float* x, int n) {
  float m = x[0];
  for (int i = 1; i < n; ++i) m = std::max(m, x[i]);
  float s = 0;
  for (int i = 0; i < n; ++i) { x[i] = std::exp(x[i] - m); s += x[i]; }
  for (int i = 0; i < n; ++i) x[i] /= s;
}

// Passive "micro-movement" heuristic. Aligns each frame's 5 landmarks to the oldest frame of
// the window with a similarity transform (removing rigid head/photo motion) and measures the
// remaining non-rigid jitter, normalised by inter-ocular distance.
// WEAK: it does not stop video replays and can be fooled by noise. It is only a speed bump.
class MotionLiveness {
 public:
  void reset() { win_.clear(); }
  void add(const float lm[10]) {
    std::array<float, 10> a;
    std::copy(lm, lm + 10, a.begin());
    win_.push_back(a);
    if (win_.size() > kMax) win_.pop_front();
  }
  size_t frames() const { return win_.size(); }
  float residual() const {
    if (win_.size() < 2) return 0.f;
    const auto& ref = win_.front();
    std::vector<std::array<float, 10>> aligned;
    for (const auto& f : win_) {
      Similarity s = estimateSimilarity(f.data(), ref.data());
      std::array<float, 10> t;
      for (int i = 0; i < 5; ++i) s.apply(f[2 * i], f[2 * i + 1], t[2 * i], t[2 * i + 1]);
      aligned.push_back(t);
    }
    std::array<float, 10> mean{};
    for (const auto& t : aligned) for (int i = 0; i < 10; ++i) mean[i] += t[i] / aligned.size();
    float eye = std::hypot(ref[0] - ref[2], ref[1] - ref[3]);
    if (eye < 1e-3f) return 0.f;
    double total = 0;
    for (const auto& t : aligned) {
      double sq = 0;
      for (int i = 0; i < 5; ++i) {
        double dx = t[2 * i] - mean[2 * i], dy = t[2 * i + 1] - mean[2 * i + 1];
        sq += dx * dx + dy * dy;
      }
      total += std::sqrt(sq / 5.0);
    }
    return float(total / aligned.size() / eye);
  }
  bool passed(float minResidual, size_t minFrames = 8) const {
    return win_.size() >= minFrames && residual() >= minResidual;
  }

 private:
  static constexpr size_t kMax = 16;
  std::deque<std::array<float, 10>> win_;
};

}  // namespace howdy
