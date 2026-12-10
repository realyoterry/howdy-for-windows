#pragma once
// Tiny portable image toolkit (packed top-down BGR8). Avoids a full OpenCV dependency.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "match.h"

namespace howdy {

struct Image {
  int w = 0, h = 0;
  std::vector<uint8_t> bgr;
  bool empty() const { return w <= 0 || h <= 0 || bgr.size() != size_t(w) * size_t(h) * 3; }
  void create(int W, int H) { w = W; h = H; bgr.assign(size_t(W) * size_t(H) * 3, 0); }
  const uint8_t* px(int x, int y) const { return &bgr[(size_t(y) * w + x) * 3]; }
  uint8_t* px(int x, int y) { return &bgr[(size_t(y) * w + x) * 3]; }
};

inline void sampleBilinear(const Image& im, float x, float y, float out[3]) {
  x = std::min(std::max(x, 0.f), float(im.w - 1));
  y = std::min(std::max(y, 0.f), float(im.h - 1));
  int x0 = int(x), y0 = int(y);
  int x1 = std::min(x0 + 1, im.w - 1), y1 = std::min(y0 + 1, im.h - 1);
  float fx = x - x0, fy = y - y0;
  const uint8_t *p00 = im.px(x0, y0), *p10 = im.px(x1, y0), *p01 = im.px(x0, y1), *p11 = im.px(x1, y1);
  for (int c = 0; c < 3; ++c) {
    float top = p00[c] + (p10[c] - p00[c]) * fx;
    float bot = p01[c] + (p11[c] - p01[c]) * fx;
    out[c] = top + (bot - top) * fy;
  }
}

// Mean luma (BT.601) sampled on a 4-pixel grid; 0..255.
inline float meanLuma(const Image& im) {
  if (im.empty()) return 0.f;
  double sum = 0;
  size_t n = 0;
  for (int y = 0; y < im.h; y += 4)
    for (int x = 0; x < im.w; x += 4) {
      const uint8_t* p = im.px(x, y);
      sum += 0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2];
      ++n;
    }
  return n ? float(sum / n) : 0.f;
}

inline Image cropResize(const Image& src, float x1, float y1, float x2, float y2, int ow, int oh) {
  Image out;
  out.create(ow, oh);
  float sx = (x2 - x1) / ow, sy = (y2 - y1) / oh;
  for (int j = 0; j < oh; ++j)
    for (int i = 0; i < ow; ++i) {
      float v[3];
      sampleBilinear(src, x1 + (i + 0.5f) * sx - 0.5f, y1 + (j + 0.5f) * sy - 0.5f, v);
      uint8_t* o = out.px(i, j);
      for (int c = 0; c < 3; ++c) o[c] = uint8_t(std::min(255.f, std::max(0.f, v[c] + 0.5f)));
    }
  return out;
}

inline Image resizeBilinear(const Image& src, int ow, int oh) {
  return cropResize(src, 0, 0, float(src.w), float(src.h), ow, oh);
}

// Aspect-preserving resize into a W x H canvas anchored top-left, zero padded.
inline Image letterbox(const Image& src, int W, int H, float& scale) {
  scale = std::min(float(W) / src.w, float(H) / src.h);
  int nw = std::max(1, int(std::lround(src.w * scale)));
  int nh = std::max(1, int(std::lround(src.h * scale)));
  nw = std::min(nw, W);
  nh = std::min(nh, H);
  Image resized = resizeBilinear(src, nw, nh);
  Image out;
  out.create(W, H);
  for (int y = 0; y < nh; ++y) std::copy_n(resized.px(0, y), size_t(nw) * 3, out.px(0, y));
  return out;
}

// Inverse-map warp: output(u,v) = src(fwd^-1(u,v)).
inline Image warpSimilarity(const Image& src, const Similarity& fwd, int ow, int oh) {
  Image out;
  out.create(ow, oh);
  for (int v = 0; v < oh; ++v)
    for (int u = 0; u < ow; ++u) {
      float sx, sy, c[3];
      fwd.applyInverse(float(u), float(v), sx, sy);
      sampleBilinear(src, sx, sy, c);
      uint8_t* o = out.px(u, v);
      for (int k = 0; k < 3; ++k) o[k] = uint8_t(std::min(255.f, std::max(0.f, c[k] + 0.5f)));
    }
  return out;
}

// Planar float tensor (0..255, no normalisation), channel order BGR or RGB.
inline void toNCHW(const Image& im, std::vector<float>& out, bool rgb) {
  size_t plane = size_t(im.w) * im.h;
  out.resize(plane * 3);
  for (size_t i = 0; i < plane; ++i) {
    const uint8_t* p = &im.bgr[i * 3];
    if (rgb) { out[i] = p[2]; out[plane + i] = p[1]; out[2 * plane + i] = p[0]; }
    else     { out[i] = p[0]; out[plane + i] = p[1]; out[2 * plane + i] = p[2]; }
  }
}

}  // namespace howdy
