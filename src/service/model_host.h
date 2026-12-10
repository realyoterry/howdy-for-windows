#pragma once
// Keeps the ONNX models resident only while they are useful: preloaded when a session locks,
// released after a period of inactivity.
#include <memory>
#include <mutex>
#include <string>
#include <windows.h>

#include "../common/log.h"
#include "../common/models.h"

namespace howdy {

class ModelHost {
 public:
  std::shared_ptr<Models> acquire(const Config& cfg, std::string& err) {
    std::lock_guard<std::mutex> lk(mu_);
    const std::string key = Models::Key(cfg);
    if (!models_ || key != key_) {
      auto m = std::make_shared<Models>();
      ULONGLONG t0 = GetTickCount64();
      if (!m->load(cfg, err)) return nullptr;
      HLOG_INFO("models loaded in %llu ms", GetTickCount64() - t0);
      models_ = std::move(m);
      key_ = key;
    }
    lastUse_ = GetTickCount64();
    return models_;
  }
  void releaseIfIdle(ULONGLONG idleMs) {
    std::lock_guard<std::mutex> lk(mu_);
    if (models_ && GetTickCount64() - lastUse_ > idleMs) {
      models_.reset();  // in-flight users keep their own shared_ptr
      HLOG_INFO("models released (idle)");
    }
  }

 private:
  std::mutex mu_;
  std::shared_ptr<Models> models_;
  std::string key_;
  ULONGLONG lastUse_ = 0;
};

}  // namespace howdy
