#pragma once
// key=value config (config.ini). Portable parsing; the file lives in %ProgramData%\HowdyForWindows
// with an Administrators/SYSTEM-only ACL.
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace howdy {

struct Config {
  float threshold = 0.60f;            // cosine similarity needed to accept a match
  float liveness_threshold = 0.70f;   // MiniFASNet "real" probability
  float motion_min = 0.004f;          // micro-movement residual (normalised by eye distance)
  std::string liveness_mode = "both"; // off | motion | model | both
  int min_face_px = 90;               // reject faces narrower than this (too far away)
  int min_luma = 28;                  // reject frames darker than this (0..255)
  int timeout_ms = 6000;              // give up and fall back to PIN/password
  int consecutive_frames = 2;         // consecutive agreeing frames required
  int detect_size = 320;              // detector input size when the model has dynamic shape
  int use_directml = 0;               // 1 = try DirectML (needs DirectML build of onnxruntime)
  int unlock_enabled = 0;             // opt in to face unlock on the lock screen
  int logon_enabled = 0;              // offer face unlock at the sign-in screen
  int max_failures = 3;               // failed attempts before a cool-down
  int lockout_seconds = 30;           // cool-down length
  std::string camera_name;            // substring of camera friendly name (empty = first camera)
  std::string model_dir;              // empty = <install dir>\models
  std::string test_source;            // video file for VM testing (test builds only)

  struct Field {
    const char* name;
    char kind;  // 'f' float, 'i' int, 's' string
    void* ptr;
    double lo, hi;
    const char* help;
  };
  std::vector<Field> fields() const;

  bool set(const std::string& key, const std::string& value, std::string* err = nullptr);
  bool get(const std::string& key, std::string& value) const;
  std::vector<std::pair<std::string, std::string>> all() const;

  static Config load(const std::filesystem::path& path);
  bool save(const std::filesystem::path& path) const;
};

}  // namespace howdy
