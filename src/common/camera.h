#pragma once
// RGB webcam capture through Windows Media Foundation (IMFSourceReader) on a worker thread.
// A hung driver can never block the caller: grab() has a timeout and close() abandons a
// stuck capture thread after 2 s instead of waiting forever.
#include <memory>
#include <string>

#include "image.h"

namespace howdy {

struct CameraOptions {
  std::wstring nameContains;  // case-insensitive substring of the friendly name; empty = first camera
  std::wstring testSource;    // video file (only honoured when built with HOWDY_ENABLE_TEST_SOURCES)
  int targetW = 640, targetH = 480;
};

class Camera {
 public:
  Camera();
  ~Camera();
  Camera(const Camera&) = delete;
  Camera& operator=(const Camera&) = delete;

  bool open(const CameraOptions& opts, std::string& err, unsigned timeoutMs = 5000);
  // Blocks until a frame newer than the previous grab() arrives. False on timeout / failure.
  bool grab(Image& out, unsigned timeoutMs);
  bool failed() const;  // capture thread hit a hard error (e.g. device unplugged)
  void close();
  std::wstring deviceName() const;

 struct Impl;  // public so the capture thread helper in camera.cpp can name it

 private:
  std::shared_ptr<Impl> p_;
};

}  // namespace howdy
