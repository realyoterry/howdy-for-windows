#pragma once
// ONNX Runtime wrappers: YuNet detector, SFace embedder, MiniFASNet anti-spoof.
#include <memory>
#include <string>
#include <vector>

#include "config.h"
#include "image.h"
#include "match.h"

namespace howdy {

class Detector {
 public:
  Detector();
  ~Detector();
  bool load(const std::wstring& path, int detectSize, bool directml, std::string& err);
  bool loaded() const;
  std::vector<Box> detect(const Image& img, float scoreThr = 0.7f) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};

class Embedder {
 public:
  Embedder();
  ~Embedder();
  bool load(const std::wstring& path, bool directml, std::string& err);
  bool loaded() const;
  // Aligns with the 5 landmarks, runs the network, returns an L2-normalised embedding.
  bool embed(const Image& img, const Box& face, std::vector<float>& out) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};

class Liveness {
 public:
  Liveness();
  ~Liveness();
  bool load(const std::wstring& path, bool directml, std::string& err);
  bool loaded() const;
  bool realScore(const Image& img, const Box& face, float& real) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};

struct Models {
  Detector det;
  Embedder emb;
  Liveness live;
  // Loads detector + embedder (required) and the anti-spoof model if the config needs it.
  bool load(const Config& cfg, std::string& err);
  // Largest detected face, if any.
  bool largestFace(const Image& img, Box& out) const;
  static std::string Key(const Config& cfg);  // changes whenever models must be reloaded
};

}  // namespace howdy
