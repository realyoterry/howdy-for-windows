// Portable unit tests (no framework, no camera, no models). Runs on Windows and Linux CI.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <random>

#include "../src/common/config.h"
#include "../src/common/image.h"
#include "../src/common/match.h"
#include "../src/common/protocol.h"
#include "../src/common/secure.h"

using namespace howdy;

static int g_fail = 0, g_total = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    ++g_total;                                                           \
    if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } \
  } while (0)
#define CHECK_NEAR(a, b, eps) CHECK(std::fabs(double(a) - double(b)) <= (eps))

static void testProtocol() {
  proto::Writer w;
  w.u8(7); w.u16(0xBEEF); w.u32(0xDEADBEEF); w.u64(0x0123456789ABCDEFull); w.f32(3.25f);
  w.wstr(std::wstring(L"DOMAIN\\user"));
  SecureWString pw; pw.assign(L"p@ss w0rd", 9);
  w.wstr(pw);
  proto::Reader r(w.buf.data(), w.buf.size());
  CHECK(r.u8() == 7);
  CHECK(r.u16() == 0xBEEF);
  CHECK(r.u32() == 0xDEADBEEF);
  CHECK(r.u64() == 0x0123456789ABCDEFull);
  CHECK_NEAR(r.f32(), 3.25f, 0);
  CHECK(r.wstr() == L"DOMAIN\\user");
  SecureWString back = r.wstr<SecureWString>();
  CHECK(back.size() == 9 && std::wstring(back.c_str()) == L"p@ss w0rd");
  CHECK(r.remaining() == 0);

  proto::Writer empty;
  empty.bytes(nullptr, 0);
  empty.wstr(std::wstring());
  SecureWString emptyPassword;
  empty.wstr(emptyPassword);
  proto::Reader er(empty.buf.data(), empty.buf.size());
  CHECK(er.wstr().empty());
  CHECK(er.wstr<SecureWString>().empty());
  std::vector<uint8_t> emptyBytes{1};
  proto::Reader noPayload(nullptr, 0);
  noPayload.bytes(emptyBytes, 0);
  CHECK(emptyBytes.empty());

  bool threw = false;
  try { r.u8(); } catch (const std::out_of_range&) { threw = true; }
  CHECK(threw);

  // Declared string length larger than the payload must throw, not over-read.
  proto::Writer bad; bad.u32(100);
  proto::Reader br(bad.buf.data(), bad.buf.size());
  threw = false;
  try { br.wstr(); } catch (const std::exception&) { threw = true; }
  CHECK(threw);

  // Oversized declared string is rejected before allocation.
  proto::Writer huge; huge.u32(0x7FFFFFFF);
  proto::Reader hr(huge.buf.data(), huge.buf.size());
  threw = false;
  try { hr.wstr(); } catch (const std::exception&) { threw = true; }
  CHECK(threw);

  SecureBytes payload(5, 9);
  SecureBytes frame = proto::encode(proto::Type::Ping, payload);
  CHECK(frame.size() == proto::kHeaderSize + 5);
  proto::Type t; uint32_t len = 0;
  CHECK(proto::parseHeader(frame.data(), t, len));
  CHECK(t == proto::Type::Ping && len == 5);
  SecureBytes ackFrame = proto::encode(proto::Type::Acknowledgement, SecureBytes{});
  CHECK(proto::parseHeader(ackFrame.data(), t, len));
  CHECK(t == proto::Type::Acknowledgement && len == 0);
  CHECK(!proto::parseHeader(nullptr, t, len));

  SecureBytes corrupt = frame; corrupt[0] ^= 0xFF;
  CHECK(!proto::parseHeader(corrupt.data(), t, len));
  SecureBytes wrongVer = frame; wrongVer[4] = 9;
  CHECK(!proto::parseHeader(wrongVer.data(), t, len));
  proto::Writer big;
  big.u32(proto::kMagic); big.u16(proto::kVersion); big.u16(1); big.u32(proto::kMaxPayload + 1);
  CHECK(!proto::parseHeader(big.buf.data(), t, len));
  proto::Writer unknown; unknown.u32(proto::kMagic); unknown.u16(proto::kVersion); unknown.u16(99); unknown.u32(0);
  CHECK(!proto::parseHeader(unknown.buf.data(), t, len));

  bool nullBufferThrew = false;
  try { proto::Reader invalid(nullptr, 1); } catch (const std::invalid_argument&) { nullBufferThrew = true; }
  CHECK(nullBufferThrew);
}

static void testMatch() {
  std::vector<float> a{1, 0, 0}, b{0, 1, 0}, c{2, 0, 0};
  CHECK_NEAR(cosine(a, a), 1.0, 1e-6);
  CHECK_NEAR(cosine(a, b), 0.0, 1e-6);
  CHECK_NEAR(cosine(a, c), 1.0, 1e-6);
  CHECK(cosine(a, std::vector<float>{1, 2}) < 0);  // dimension mismatch never matches
  std::vector<float> z{0, 0, 0};
  CHECK(cosine(a, z) < 0);
  std::vector<float> n{3, 4};
  l2normalize(n);
  CHECK_NEAR(n[0], 0.6, 1e-6); CHECK_NEAR(n[1], 0.8, 1e-6);

  // Recover a known similarity (rotate 20 deg, scale 1.5, translate) from landmark pairs.
  const double th = 20.0 * 3.14159265358979323846 / 180.0, sc = 1.5;
  float src[10];
  for (int i = 0; i < 5; ++i) {
    float x = kAlignTemplate[2 * i], y = kAlignTemplate[2 * i + 1];
    src[2 * i] = float(sc * (std::cos(th) * x - std::sin(th) * y) + 100);
    src[2 * i + 1] = float(sc * (std::sin(th) * x + std::cos(th) * y) - 30);
  }
  Similarity s = estimateSimilarity(src, kAlignTemplate);
  for (int i = 0; i < 5; ++i) {
    float ox, oy;
    s.apply(src[2 * i], src[2 * i + 1], ox, oy);
    CHECK_NEAR(ox, kAlignTemplate[2 * i], 1e-2);
    CHECK_NEAR(oy, kAlignTemplate[2 * i + 1], 1e-2);
    float bx, by;
    s.applyInverse(ox, oy, bx, by);
    CHECK_NEAR(bx, src[2 * i], 1e-2);
    CHECK_NEAR(by, src[2 * i + 1], 1e-2);
  }

  Box b1; b1.x1 = 0; b1.y1 = 0; b1.x2 = 10; b1.y2 = 10; b1.score = 0.9f;
  Box b2 = b1; b2.x1 = 1; b2.score = 0.8f;
  Box b3; b3.x1 = 50; b3.y1 = 50; b3.x2 = 60; b3.y2 = 60; b3.score = 0.7f;
  auto kept = nms({b2, b3, b1}, 0.3f);
  CHECK(kept.size() == 2);
  CHECK_NEAR(kept[0].score, 0.9, 1e-6);

  float sm[3] = {1, 2, 3};
  softmax(sm, 3);
  CHECK_NEAR(sm[0] + sm[1] + sm[2], 1.0, 1e-5);
  CHECK(sm[2] > sm[1] && sm[1] > sm[0]);
}

static void testImage() {
  Image im; im.create(64, 48);
  std::fill(im.bgr.begin(), im.bgr.end(), std::uint8_t{100});
  CHECK_NEAR(meanLuma(im), 100.0, 0.5);
  float scale;
  Image lb = letterbox(im, 32, 32, scale);
  CHECK(lb.w == 32 && lb.h == 32);
  CHECK_NEAR(scale, 0.5, 1e-6);
  CHECK(*lb.px(0, 0) == 100);
  CHECK(*lb.px(31, 31) == 0);  // padded region
  Similarity ident;
  Image wr = warpSimilarity(im, ident, 16, 16);
  CHECK(*wr.px(8, 8) == 100);
  std::vector<float> t;
  Image px; px.create(1, 1); px.bgr = {10, 20, 30};
  toNCHW(px, t, true);
  CHECK(t[0] == 30 && t[1] == 20 && t[2] == 10);
  toNCHW(px, t, false);
  CHECK(t[0] == 10 && t[2] == 30);
  Image dark; dark.create(16, 16);
  CHECK(meanLuma(dark) < 1.0);
}

static void testConfig() {
  Config c;
  std::string err;
  CHECK_NEAR(c.threshold, 0.60, 1e-6);
  CHECK(c.unlock_enabled == 0);
  CHECK(c.set("threshold", "0.1", &err));
  CHECK_NEAR(c.threshold, 0.60, 1e-6);
  CHECK(!c.set("threshold", "nan", &err));
  CHECK(!c.set("timeout_ms", "inf", &err));
  CHECK(c.set("threshold", "0.6", &err));
  CHECK_NEAR(c.threshold, 0.6, 1e-6);
  CHECK(c.set("threshold", "5", &err));           // clamped, not rejected
  CHECK_NEAR(c.threshold, 0.95, 1e-6);
  CHECK(!c.set("threshold", "abc", &err));
  CHECK(!c.set("liveness_mode", "sometimes", &err));
  CHECK(c.set("liveness_mode", "motion", &err));
  CHECK(!c.set("no_such_key", "1", &err));
  CHECK(c.set("min_face_px", "2", &err));
  CHECK(c.min_face_px == 40);

  std::random_device rd;
  std::mt19937_64 rng(rd());
  std::filesystem::path dir;
  std::error_code ec;
  bool created = false;
  for (int attempt = 0; attempt < 32 && !created; ++attempt) {
    dir = std::filesystem::temp_directory_path() / ("howdy_test_cfg_" + std::to_string(rng()));
    ec.clear();
    created = std::filesystem::create_directory(dir, ec);
    CHECK(!ec);
  }
  CHECK(created);
  if (!created) return;
  auto path = dir / "config.ini";
  c.set("camera_name", "Integrated", &err);
  CHECK(c.save(path));
  Config d = Config::load(path);
  CHECK(d.liveness_mode == "motion" && d.camera_name == "Integrated" && d.min_face_px == 40);
  CHECK_NEAR(d.threshold, 0.95, 1e-6);
  Config missing = Config::load(dir / "nope.ini");
  CHECK_NEAR(missing.threshold, 0.60, 1e-6);
  std::filesystem::remove_all(dir, ec);
  CHECK(!ec);
}

static void testMotion() {
  std::mt19937 rng(1);
  std::normal_distribution<float> noise(0.f, 0.6f);
  const float base[10] = {200, 200, 260, 200, 230, 240, 205, 280, 255, 280};

  MotionLiveness still;
  for (int i = 0; i < 12; ++i) still.add(base);
  CHECK(!still.passed(0.004f));

  // Rigid motion (translate + rotate + scale) must be cancelled by the alignment.
  MotionLiveness rigid;
  for (int i = 0; i < 12; ++i) {
    float th = 0.02f * i, sc = 1.f + 0.01f * i, f[10];
    for (int k = 0; k < 5; ++k) {
      float x = base[2 * k], y = base[2 * k + 1];
      f[2 * k] = sc * (std::cos(th) * x - std::sin(th) * y) + 3 * i;
      f[2 * k + 1] = sc * (std::sin(th) * x + std::cos(th) * y) - 2 * i;
    }
    rigid.add(f);
  }
  CHECK(rigid.residual() < 1e-3f);
  CHECK(!rigid.passed(0.004f));

  MotionLiveness live;
  for (int i = 0; i < 12; ++i) {
    float f[10];
    for (int k = 0; k < 10; ++k) f[k] = base[k] + noise(rng);
    live.add(f);
  }
  CHECK(live.residual() > 0.004f);
  CHECK(live.passed(0.004f));
  MotionLiveness few;
  few.add(base);
  CHECK(!few.passed(0.0f));  // too few frames
}

static void testSecure() {
  SecureWString s;
  s.assign(L"secret", 6);
  CHECK(s.size() == 6);
  s.wipe();
  CHECK(s.empty() && s.c_str()[0] == 0);
}

int main() {
  testProtocol();
  testMatch();
  testImage();
  testConfig();
  testMotion();
  testSecure();
  std::printf("%d checks, %d failed\n", g_total, g_fail);
  return g_fail ? 1 : 0;
}
