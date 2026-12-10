#include "config.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace howdy {

std::vector<Config::Field> Config::fields() const {
  Config* s = const_cast<Config*>(this);
  return {
      {"threshold", 'f', &s->threshold, 0.60, 0.95, "cosine similarity required to accept a match (higher = stricter)"},
      {"liveness_threshold", 'f', &s->liveness_threshold, 0.05, 0.99, "anti-spoof model 'real' probability required"},
      {"motion_min", 'f', &s->motion_min, 0.0, 0.5, "micro-movement residual required (motion liveness)"},
      {"liveness_mode", 's', &s->liveness_mode, 0, 0, "off | motion | model | both"},
      {"min_face_px", 'i', &s->min_face_px, 40, 1000, "minimum face width in pixels"},
      {"min_luma", 'i', &s->min_luma, 0, 200, "minimum average brightness (0-255)"},
      {"timeout_ms", 'i', &s->timeout_ms, 1500, 30000, "scan timeout before falling back to PIN/password"},
      {"consecutive_frames", 'i', &s->consecutive_frames, 1, 10, "consecutive agreeing frames required"},
      {"detect_size", 'i', &s->detect_size, 160, 1280, "detector input size (dynamic-shape models)"},
      {"use_directml", 'i', &s->use_directml, 0, 1, "1 = use DirectML if available"},
      {"unlock_enabled", 'i', &s->unlock_enabled, 0, 1, "offer face unlock on the lock screen"},
      {"logon_enabled", 'i', &s->logon_enabled, 0, 1, "offer face unlock at the sign-in screen"},
      {"max_failures", 'i', &s->max_failures, 1, 20, "failed scans before a cool-down"},
      {"lockout_seconds", 'i', &s->lockout_seconds, 5, 3600, "cool-down length in seconds"},
      {"camera_name", 's', &s->camera_name, 0, 0, "substring of the camera name (empty = first camera)"},
      {"model_dir", 's', &s->model_dir, 0, 0, "model directory (empty = <install dir>\\models)"},
      {"test_source", 's', &s->test_source, 0, 0, "video file used instead of a camera (test builds only)"},
  };
}

static std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

bool Config::set(const std::string& key, const std::string& value, std::string* err) {
  for (const Field& f : fields()) {
    if (key != f.name) continue;
    if (f.kind == 's') {
      std::string v = trim(value);
      if (key == "liveness_mode" && v != "off" && v != "motion" && v != "model" && v != "both") {
        if (err) *err = "liveness_mode must be off, motion, model or both";
        return false;
      }
      if (v.size() > 512) { if (err) *err = "value too long"; return false; }
      *static_cast<std::string*>(f.ptr) = v;
      return true;
    }
    char* end = nullptr;
    std::string v = trim(value);
    double d = std::strtod(v.c_str(), &end);
    if (v.empty() || end == v.c_str() || *end != '\0') {
      if (err) *err = "not a number: " + value;
      return false;
    }
    if (!std::isfinite(d)) {
      if (err) *err = "number must be finite: " + value;
      return false;
    }
    d = std::min(std::max(d, f.lo), f.hi);  // clamp rather than reject
    if (f.kind == 'f') *static_cast<float*>(f.ptr) = float(d);
    else *static_cast<int*>(f.ptr) = int(d);
    return true;
  }
  if (err) *err = "unknown key: " + key;
  return false;
}

bool Config::get(const std::string& key, std::string& value) const {
  for (const Field& f : fields()) {
    if (key != f.name) continue;
    if (f.kind == 's') value = *static_cast<std::string*>(f.ptr);
    else if (f.kind == 'f') { char b[32]; std::snprintf(b, sizeof b, "%g", *static_cast<float*>(f.ptr)); value = b; }
    else value = std::to_string(*static_cast<int*>(f.ptr));
    return true;
  }
  return false;
}

std::vector<std::pair<std::string, std::string>> Config::all() const {
  std::vector<std::pair<std::string, std::string>> out;
  for (const Field& f : fields()) {
    std::string v;
    get(f.name, v);
    out.emplace_back(f.name, v);
  }
  return out;
}

Config Config::load(const std::filesystem::path& path) {
  Config c;
  std::ifstream in(path);
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#' || line[0] == ';') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    c.set(trim(line.substr(0, eq)), line.substr(eq + 1));  // invalid lines are ignored
  }
  return c;
}

bool Config::save(const std::filesystem::path& path) const {
  namespace fs = std::filesystem;
  fs::path final = path, tmp = final;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    if (!out) return false;
    out << "# Howdy for Windows configuration. Edit with `howdy-app config set KEY VALUE` or the settings UI.\n";
    for (const Field& f : fields()) {
      std::string v;
      get(f.name, v);
      out << "# " << f.help << "\n" << f.name << "=" << v << "\n";
    }
    if (!out) return false;
  }
  std::error_code ec;
  fs::rename(tmp, final, ec);
  return !ec;
}

}  // namespace howdy
