#include "camera.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <cwctype>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "log.h"
#include "win_util.h"

using Microsoft::WRL::ComPtr;

namespace howdy {

struct Camera::Impl {
  std::thread th;
  std::mutex m;
  std::condition_variable cv;
  std::atomic<bool> stop{false}, finished{false}, failed{false};
  bool inited = false, initOk = false;
  std::string initErr;
  CameraOptions opts;
  Image latest;
  uint64_t seq = 0, lastSeq = 0;
  std::wstring name;
};

namespace {

bool ContainsNoCase(const std::wstring& hay, const std::wstring& needle) {
  if (needle.empty()) return true;
  auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
                        [](wchar_t a, wchar_t b) { return towlower(a) == towlower(b); });
  return it != hay.end();
}

struct Format { UINT32 w = 0, h = 0; INT32 stride = 0; };

bool ReadFormat(IMFSourceReader* reader, Format& f) {
  ComPtr<IMFMediaType> mt;
  if (FAILED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &mt))) return false;
  if (FAILED(MFGetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, &f.w, &f.h))) return false;
  UINT32 s = 0;
  // RGB32 from the video processor is normally bottom-up (negative stride).
  f.stride = SUCCEEDED(mt->GetUINT32(MF_MT_DEFAULT_STRIDE, &s)) ? INT32(s) : -INT32(f.w * 4);
  return f.w > 0 && f.h > 0;
}

bool CreateReader(const CameraOptions& o, ComPtr<IMFSourceReader>& reader, ComPtr<IMFMediaSource>& source,
                  Format& fmt, std::wstring& name, std::string& err) {
  ComPtr<IMFAttributes> ra;
  MFCreateAttributes(&ra, 2);
  ra->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);  // lets MF convert YUY2/NV12/MJPG -> RGB32

  if (!o.testSource.empty()) {
#ifdef HOWDY_ENABLE_TEST_SOURCES
    name = L"test-source";
    if (FAILED(MFCreateSourceReaderFromURL(o.testSource.c_str(), ra.Get(), &reader))) { err = "cannot open test_source"; return false; }
#else
    err = "test_source is disabled in this build";
    return false;
#endif
  } else {
    ComPtr<IMFAttributes> q;
    MFCreateAttributes(&q, 1);
    q->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devs = nullptr;
    UINT32 count = 0;
    if (FAILED(MFEnumDeviceSources(q.Get(), &devs, &count)) || count == 0) {
      CoTaskMemFree(devs);
      err = "no camera found";
      return false;
    }
    int pick = -1;
    for (UINT32 i = 0; i < count && pick < 0; ++i) {
      WCHAR* n = nullptr;
      UINT32 len = 0;
      if (SUCCEEDED(devs[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &n, &len))) {
        if (ContainsNoCase(std::wstring(n, len), o.nameContains)) { pick = int(i); name.assign(n, len); }
        CoTaskMemFree(n);
      }
    }
    HRESULT hr = pick >= 0 ? devs[pick]->ActivateObject(IID_PPV_ARGS(&source)) : E_FAIL;
    for (UINT32 i = 0; i < count; ++i) devs[i]->Release();
    CoTaskMemFree(devs);
    if (FAILED(hr)) { err = pick < 0 ? "no camera matches camera_name" : "camera could not be activated (in use or blocked by privacy settings?)"; return false; }
    if (FAILED(MFCreateSourceReaderFromMediaSource(source.Get(), ra.Get(), &reader))) { err = "cannot create source reader"; return false; }
  }

  // Pick the native mode closest to the target resolution, then ask MF for RGB32 output.
  DWORD best = 0;
  long bestScore = LONG_MAX;
  bool found = false;
  for (DWORD i = 0;; ++i) {
    ComPtr<IMFMediaType> t;
    if (FAILED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, i, &t))) break;
    UINT32 w = 0, h = 0;
    if (FAILED(MFGetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, &w, &h))) continue;
    long s = labs(long(w) * long(h) - long(o.targetW) * long(o.targetH));
    if (s < bestScore) { bestScore = s; best = i; found = true; }
  }
  if (found) {
    ComPtr<IMFMediaType> t;
    if (SUCCEEDED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, best, &t)))
      reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, t.Get());
  }
  ComPtr<IMFMediaType> out;
  MFCreateMediaType(&out);
  out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
  if (FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, out.Get()))) {
    err = "camera cannot deliver RGB frames";
    return false;
  }
  reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
  if (!ReadFormat(reader.Get(), fmt)) { err = "cannot read camera format"; return false; }
  return true;
}

bool ToImage(IMFSample* sample, const Format& f, Image& img) {
  ComPtr<IMFMediaBuffer> buf;
  if (FAILED(sample->ConvertToContiguousBuffer(&buf))) return false;
  BYTE* data = nullptr;
  DWORD maxLen = 0, curLen = 0;
  if (FAILED(buf->Lock(&data, &maxLen, &curLen))) return false;
  const size_t stride = size_t(f.stride < 0 ? -f.stride : f.stride);
  bool ok = stride >= size_t(f.w) * 4 && curLen >= stride * f.h;
  if (ok) {
    img.create(int(f.w), int(f.h));
    for (UINT32 y = 0; y < f.h; ++y) {
      const BYTE* row = data + (f.stride < 0 ? size_t(f.h - 1 - y) : size_t(y)) * stride;
      uint8_t* dst = img.px(0, int(y));
      for (UINT32 x = 0; x < f.w; ++x) { dst[3 * x] = row[4 * x]; dst[3 * x + 1] = row[4 * x + 1]; dst[3 * x + 2] = row[4 * x + 2]; }
    }
  }
  buf->Unlock();
  return ok;
}

void Run(std::shared_ptr<Camera::Impl> p) {
  HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  bool mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
  ComPtr<IMFSourceReader> reader;
  ComPtr<IMFMediaSource> source;
  Format fmt;
  std::string err;
  std::wstring name;
  bool ok = mf && CreateReader(p->opts, reader, source, fmt, name, err);
  if (!mf) err = "Media Foundation unavailable";
  {
    std::lock_guard<std::mutex> lk(p->m);
    p->initOk = ok;
    p->initErr = err;
    p->name = name;
    p->inited = true;
  }
  p->cv.notify_all();

  while (ok && !p->stop) {
    DWORD actual = 0, flags = 0;
    LONGLONG ts = 0;
    ComPtr<IMFSample> sample;
    HRESULT hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &actual, &flags, &ts, &sample);
    if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) { p->failed = true; break; }
    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
      if (p->opts.testSource.empty()) { p->failed = true; break; }
      PROPVARIANT pv;
      PropVariantInit(&pv);
      pv.vt = VT_I8;
      pv.hVal.QuadPart = 0;
      reader->SetCurrentPosition(GUID_NULL, pv);
      continue;
    }
    if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) ReadFormat(reader.Get(), fmt);
    if (!sample) continue;
    Image img;
    if (!ToImage(sample.Get(), fmt, img)) continue;
    {
      std::lock_guard<std::mutex> lk(p->m);
      p->latest = std::move(img);
      ++p->seq;
    }
    p->cv.notify_all();
    if (!p->opts.testSource.empty()) Sleep(33);  // pace file playback like a 30 fps camera
  }

  if (source) source->Shutdown();
  reader.Reset();
  source.Reset();
  if (mf) MFShutdown();
  if (SUCCEEDED(co)) CoUninitialize();
  p->finished = true;
  p->cv.notify_all();
}

}  // namespace

Camera::Camera() : p_(std::make_shared<Impl>()) {}
Camera::~Camera() { close(); }

bool Camera::open(const CameraOptions& opts, std::string& err, unsigned timeoutMs) {
  close();
  p_ = std::make_shared<Impl>();
  p_->opts = opts;
  auto p = p_;
  p->th = std::thread([p] { Run(p); });
  std::unique_lock<std::mutex> lk(p->m);
  if (!p->cv.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return p->inited; })) {
    err = "camera did not respond in time";
    lk.unlock();
    close();
    return false;
  }
  if (!p->initOk) { err = p->initErr; lk.unlock(); close(); return false; }
  return true;
}

bool Camera::grab(Image& out, unsigned timeoutMs) {
  auto p = p_;
  std::unique_lock<std::mutex> lk(p->m);
  p->cv.wait_for(lk, std::chrono::milliseconds(timeoutMs),
                 [&] { return p->seq != p->lastSeq || p->failed || p->finished; });
  if (p->seq == p->lastSeq) return false;
  out = p->latest;
  p->lastSeq = p->seq;
  return true;
}

bool Camera::failed() const { return p_->failed || (p_->finished && p_->inited && !p_->stop); }

void Camera::close() {
  auto p = p_;
  if (!p || !p->th.joinable()) return;
  p->stop = true;
  {
    std::unique_lock<std::mutex> lk(p->m);
    p->cv.wait_for(lk, std::chrono::seconds(2), [&] { return p->finished.load(); });
  }
  if (p->finished) p->th.join();
  else { HLOG_WARN("camera thread did not stop in 2s; abandoning it"); p->th.detach(); }
}

std::wstring Camera::deviceName() const {
  std::lock_guard<std::mutex> lk(p_->m);
  return p_->name;
}

}  // namespace howdy
