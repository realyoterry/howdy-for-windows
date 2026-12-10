#include "auth.h"

#include "../common/camera.h"
#include "../common/log.h"
#include "../common/win_util.h"
#include "session.h"

namespace howdy {

using proto::Status;

namespace {
std::mutex g_cameraMutex;  // one scan at a time
bool NeedsMotion(const Config& c) { return c.liveness_mode == "motion" || c.liveness_mode == "both"; }
bool NeedsModel(const Config& c) { return c.liveness_mode == "model" || c.liveness_mode == "both"; }
}  // namespace

AuthResult Authenticator::run(const AuthContext& ctx, const std::function<void(Status)>& notify,
                              const std::function<bool()>& cancelled) {
  AuthResult res;
  const Config cfg = Config::load(win::ConfigPath());
  if (ctx.scenario != 1 && ctx.scenario != 2) { res.status = Status::NotAllowed; return res; }
  const bool unlock = ctx.scenario == 2;
  if ((unlock && !cfg.unlock_enabled) || (!unlock && !cfg.logon_enabled)) { res.status = Status::Disabled; return res; }

  {
    std::lock_guard<std::mutex> lk(mu_);
    if (GetTickCount64() < lockoutUntil_) { res.status = Status::RateLimited; return res; }
  }

  // Bind the requested credential-provider scenario to a confirmed session state and identity.
  SessionInfo si;
  const bool sessionAllowed =
      QuerySession(ctx.sessionId, si) && si.userKnown && si.domainKnown &&
      (unlock ? (si.locked && !si.user.empty() && !si.domain.empty()) : si.user.empty());
  if (!sessionAllowed) {
    HLOG_WARN("auth refused: session %lu does not match the requested sign-in scenario", ctx.sessionId);
    res.status = Status::NotAllowed;
    return res;
  }

  std::vector<UserRecord> cand;
  for (auto& r : store_.loadAll()) {
    bool mine = !unlock || (win::PathEqualsNoCase(r.user, si.user) && win::PathEqualsNoCase(r.domain, si.domain));
    if (mine && !r.templates.empty()) cand.push_back(std::move(r));
  }
  if (cand.empty()) { res.status = Status::NoEnrollment; return res; }

  std::unique_lock<std::mutex> camLock(g_cameraMutex, std::try_to_lock);
  if (!camLock.owns_lock()) { res.status = Status::Busy; return res; }

  std::string err;
  std::shared_ptr<Models> models = host_.acquire(cfg, err);
  if (!models) { HLOG_ERROR("model load failed: %s", err.c_str()); res.status = Status::InternalError; return res; }

  CameraOptions co;
  co.nameContains = win::Widen(cfg.camera_name);
  co.testSource = win::Widen(cfg.test_source);
  Camera cam;
  if (!cam.open(co, err)) { HLOG_WARN("camera open failed: %s", err.c_str()); res.status = Status::CameraUnavailable; return res; }

  const ULONGLONG t0 = GetTickCount64();
  Status lastSent = Status(0), lastBad = Status::TimedOut;
  ULONGLONG lastSentAt = 0;
  auto send = [&](Status s) {
    ULONGLONG now = GetTickCount64();
    if (s != lastSent || now - lastSentAt > 1500) { notify(s); lastSent = s; lastSentAt = now; }
  };
  send(Status::Searching);

  MotionLiveness motion;
  int matchRun = 0, lastUser = -1, modelRun = 0;
  bool gotFrame = false, sawFace = false, matchedNotLive = false;
  auto resetTracking = [&] {
    motion.reset();
    matchRun = modelRun = 0;
    lastUser = -1;
  };

  while (GetTickCount64() - t0 < ULONGLONG(cfg.timeout_ms)) {
    if (cancelled()) { res.status = Status::Cancelled; return res; }
    Image frame;
    if (!cam.grab(frame, 400)) {
      if (cam.failed()) break;
      continue;
    }
    gotFrame = true;

    if (meanLuma(frame) < float(cfg.min_luma)) {
      resetTracking();
      if (GetTickCount64() - t0 > 1500) { send(Status::LowLight); lastBad = Status::LowLight; }  // sensors need ~1 s to expose
      continue;
    }
    Box face;
    if (!models->largestFace(frame, face)) { resetTracking(); continue; }
    sawFace = true;
    if (face.w() < float(cfg.min_face_px)) { resetTracking(); send(Status::TooFar); lastBad = Status::TooFar; continue; }

    std::vector<float> emb;
    if (!models->emb.embed(frame, face, emb)) { resetTracking(); continue; }
    int bestUser = -1;
    float bestScore = -1.f;
    for (size_t u = 0; u < cand.size(); ++u)
      for (const auto& t : cand[u].templates) {
        float s = cosine(emb, t);
        if (s > bestScore) { bestScore = s; bestUser = int(u); }
      }

    if (bestScore >= cfg.threshold) {
      if (bestUser != lastUser) resetTracking();
      lastUser = bestUser;
      ++matchRun;
    } else {
      resetTracking();
      send(Status::NotRecognized); lastBad = Status::NotRecognized;
      continue;
    }

    motion.add(face.lm);
    if (NeedsModel(cfg)) {
      float real = 0;
      if (models->live.realScore(frame, face, real) && real >= cfg.liveness_threshold) ++modelRun;
      else { modelRun = 0; send(Status::SpoofSuspected); lastBad = Status::SpoofSuspected; }
    }

    const bool liveOk = (!NeedsMotion(cfg) || motion.passed(cfg.motion_min)) &&
                        (!NeedsModel(cfg) || modelRun >= cfg.consecutive_frames);
    if (matchRun >= cfg.consecutive_frames) {
      if (!liveOk) { matchedNotLive = true; continue; }
      const UserRecord& u = cand[size_t(bestUser)];
      if (u.stale) { res.status = Status::StoredPasswordInvalid; return res; }
      if (!store_.getPassword(u, res.password)) { HLOG_ERROR("cannot decrypt stored password"); res.status = Status::InternalError; return res; }
      res.domain = u.domain;
      res.user = u.user;
      res.status = Status::Success;
      { std::lock_guard<std::mutex> lk(mu_); failures_ = 0; }
      HLOG_INFO("face match for session %lu in %llu ms (score %.2f)", ctx.sessionId, GetTickCount64() - t0, bestScore);
      return res;
    }
  }

  if (!gotFrame) { res.status = Status::CameraUnavailable; return res; }
  if (matchedNotLive) res.status = Status::SpoofSuspected;
  else if (sawFace) res.status = (lastBad == Status::TooFar || lastBad == Status::SpoofSuspected) ? lastBad : Status::NotRecognized;
  else res.status = (lastBad == Status::LowLight) ? Status::LowLight : Status::TimedOut;

  if (sawFace && res.status != Status::TooFar) {  // a face was presented but not accepted
    std::lock_guard<std::mutex> lk(mu_);
    if (++failures_ >= cfg.max_failures) {
      lockoutUntil_ = GetTickCount64() + ULONGLONG(cfg.lockout_seconds) * 1000;
      failures_ = 0;
      HLOG_WARN("too many failed scans; face unlock paused for %d s", cfg.lockout_seconds);
    }
  }
  return res;
}

}  // namespace howdy
