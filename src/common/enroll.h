#pragma once
// Collects face samples for enrollment (shared by the CLI and the GUI).
#include <chrono>
#include <string>
#include <vector>

#include "models.h"

namespace howdy {

class SampleCollector {
 public:
  enum class Result { Added, NoFace, TooDark, TooFar, MultipleFaces, DifferentPerson, Wait, Done };

  SampleCollector(const Models& models, const Config& cfg, size_t target = 8) : m_(models), cfg_(cfg), target_(target) {}

  Result feed(const Image& img, Box* faceOut = nullptr) {
    using namespace std::chrono;
    if (samples_.size() >= target_) return Result::Done;
    if (meanLuma(img) < float(cfg_.min_luma)) return Result::TooDark;
    auto faces = m_.det.detect(img);
    if (faces.empty()) return Result::NoFace;
    std::sort(faces.begin(), faces.end(), [](const Box& a, const Box& b) { return a.area() > b.area(); });
    const Box& f = faces[0];
    if (faceOut) *faceOut = f;
    if (faces.size() > 1 && faces[1].area() > f.area() * 0.5f) return Result::MultipleFaces;  // don't enroll a bystander
    if (f.w() < float(cfg_.min_face_px)) return Result::TooFar;
    auto now = steady_clock::now();
    if (!samples_.empty() && now - last_ < milliseconds(2500)) return Result::Wait;  // leave time to move into the next pose
    std::vector<float> e;
    if (!m_.emb.embed(img, f, e)) return Result::NoFace;
    if (!samples_.empty() && cosine(e, samples_[0]) < 0.30f) return Result::DifferentPerson;
    samples_.push_back(std::move(e));
    last_ = now;
    return samples_.size() >= target_ ? Result::Done : Result::Added;
  }

  size_t count() const { return samples_.size(); }
  size_t target() const { return target_; }
  const std::vector<std::vector<float>>& samples() const { return samples_; }

  static const wchar_t* Prompt(size_t n) {
    static const wchar_t* p[] = {L"Look straight at the camera", L"Keep looking at the camera", L"Turn your head slightly left",
                                 L"Turn your head slightly right", L"Tilt your chin up a little", L"Tilt your chin down a little",
                                 L"Look straight again", L"Last one - a natural expression"};
    return p[n < 8 ? n : 7];
  }
  static const wchar_t* Describe(Result r) {
    switch (r) {
      case Result::NoFace: return L"No face found";
      case Result::TooDark: return L"Too dark - add some light";
      case Result::TooFar: return L"Move closer";
      case Result::MultipleFaces: return L"Only one person in view, please";
      case Result::DifferentPerson: return L"That looks like a different person";
      default: return L"";
    }
  }

 private:
  const Models& m_;
  Config cfg_;
  size_t target_;
  std::vector<std::vector<float>> samples_;
  std::chrono::steady_clock::time_point last_{};
};

}  // namespace howdy
