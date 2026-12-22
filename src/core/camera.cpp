#include "camera.hpp"
#include "logger.hpp"
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace winhowdy {

template <typename T>
static void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

static bool EnsureMediaFoundation() {
    static bool s_started = false;
    static HRESULT s_hr = E_FAIL;
    if (!s_started) {
        s_started = true;
        s_hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
        if (FAILED(s_hr)) {
            log::Error("MFStartup failed: " + std::to_string(s_hr));
        }
    }
    return SUCCEEDED(s_hr);
}

struct CameraCapture::Impl {
    IMFMediaSource* source = nullptr;
    IMFSourceReader* reader = nullptr;
    LONG stride = 0;
    bool bottomUp = false;
};

CameraCapture::CameraCapture() : m_impl(new Impl()) {}

CameraCapture::~CameraCapture() {
    Close();
    delete m_impl;
    m_impl = nullptr;
}

std::vector<CameraDevice> CameraCapture::EnumerateCameras() {
    std::vector<CameraDevice> result;
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool shouldUninit = (hrCo == S_OK || hrCo == S_FALSE);

    if (!EnsureMediaFoundation()) {
        if (shouldUninit) CoUninitialize();
        return result;
    }

    IMFAttributes* attrs = nullptr;
    HRESULT hr = MFCreateAttributes(&attrs, 1);
    if (SUCCEEDED(hr)) {
        hr = attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                            MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    }

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (SUCCEEDED(hr)) {
        hr = MFEnumDeviceSources(attrs, &devices, &count);
    }

    if (SUCCEEDED(hr) && devices) {
        for (UINT32 i = 0; i < count; ++i) {
            CameraDevice dev;
            dev.index = static_cast<int>(i);

            WCHAR* name = nullptr;
            UINT32 nameLen = 0;
            if (SUCCEEDED(devices[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &nameLen)) && name) {
                dev.friendlyName = name;
                CoTaskMemFree(name);
            } else {
                dev.friendlyName = L"Camera " + std::to_wstring(i);
            }

            WCHAR* link = nullptr;
            UINT32 linkLen = 0;
            if (SUCCEEDED(devices[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &link, &linkLen)) && link) {
                dev.symbolicLink = link;
                CoTaskMemFree(link);
            }

            result.push_back(std::move(dev));
            SafeRelease(devices[i]);
        }
        CoTaskMemFree(devices);
    }

    SafeRelease(attrs);
    if (shouldUninit) CoUninitialize();
    return result;
}

bool CameraCapture::Open(int cameraIndex,
                         const std::string& preferredSymbolicLink,
                         int targetWidth,
                         int targetHeight,
                         std::wstring* errorOut) {
    Close();

    if (!EnsureMediaFoundation()) {
        if (errorOut) *errorOut = L"Media Foundation initialization failed.";
        return false;
    }

    IMFAttributes* attrs = nullptr;
    HRESULT hr = MFCreateAttributes(&attrs, 1);
    if (SUCCEEDED(hr)) {
        hr = attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                            MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    }

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (SUCCEEDED(hr)) {
        hr = MFEnumDeviceSources(attrs, &devices, &count);
    }
    SafeRelease(attrs);

    if (FAILED(hr) || count == 0) {
        if (errorOut) *errorOut = L"No Windows RGB camera detected.";
        log::Error("MFEnumDeviceSources found 0 cameras");
        return false;
    }

    UINT32 chosen = 0;
    bool matchedPreferred = false;
    if (!preferredSymbolicLink.empty()) {
        std::wstring widePref(preferredSymbolicLink.begin(), preferredSymbolicLink.end());
        for (UINT32 i = 0; i < count; ++i) {
            WCHAR* link = nullptr;
            UINT32 linkLen = 0;
            if (SUCCEEDED(devices[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &link, &linkLen)) && link) {
                if (widePref == link) {
                    chosen = i;
                    matchedPreferred = true;
                }
                CoTaskMemFree(link);
            }
            if (matchedPreferred) break;
        }
    }
    if (!matchedPreferred) {
        if (cameraIndex >= 0 && static_cast<UINT32>(cameraIndex) < count) {
            chosen = static_cast<UINT32>(cameraIndex);
        } else {
            chosen = 0;
        }
    }

    WCHAR* friendly = nullptr;
    UINT32 friendlyLen = 0;
    if (SUCCEEDED(devices[chosen]->GetAllocatedString(
            MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &friendly, &friendlyLen)) && friendly) {
        m_activeName = friendly;
        CoTaskMemFree(friendly);
    }

    hr = devices[chosen]->ActivateObject(IID_PPV_ARGS(&m_impl->source));
    for (UINT32 i = 0; i < count; ++i) {
        SafeRelease(devices[i]);
    }
    CoTaskMemFree(devices);

    if (FAILED(hr) || !m_impl->source) {
        if (errorOut) *errorOut = L"Failed to open camera (it may be in use by another app).";
        log::Error("ActivateObject failed: " + std::to_string(hr));
        Close();
        return false;
    }

    IMFAttributes* readerAttrs = nullptr;
    MFCreateAttributes(&readerAttrs, 1);
    if (readerAttrs) {
        readerAttrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    }

    hr = MFCreateSourceReaderFromMediaSource(m_impl->source, readerAttrs, &m_impl->reader);
    SafeRelease(readerAttrs);

    if (FAILED(hr) || !m_impl->reader) {
        if (errorOut) *errorOut = L"Failed to create camera reader.";
        log::Error("MFCreateSourceReaderFromMediaSource failed: " + std::to_string(hr));
        Close();
        return false;
    }

    // Request RGB32 output with preferred lightweight resolution (~640x480)
    IMFMediaType* outType = nullptr;
    hr = MFCreateMediaType(&outType);
    if (SUCCEEDED(hr)) {
        outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        MFSetAttributeSize(outType, MF_MT_FRAME_SIZE,
                           static_cast<UINT32>(targetWidth),
                           static_cast<UINT32>(targetHeight));
        hr = m_impl->reader->SetCurrentMediaType(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, outType);
        SafeRelease(outType);
    }

    // Fallback: ask for RGB32 without forcing frame size
    if (FAILED(hr)) {
        hr = MFCreateMediaType(&outType);
        if (SUCCEEDED(hr)) {
            outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            hr = m_impl->reader->SetCurrentMediaType(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, outType);
            SafeRelease(outType);
        }
    }

    if (FAILED(hr)) {
        if (errorOut) *errorOut = L"Camera does not support RGB32 video conversion.";
        log::Error("SetCurrentMediaType RGB32 failed: " + std::to_string(hr));
        Close();
        return false;
    }

    // Query negotiated dimensions and stride
    IMFMediaType* currentType = nullptr;
    hr = m_impl->reader->GetCurrentMediaType(
        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &currentType);
    if (SUCCEEDED(hr) && currentType) {
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(MFGetAttributeSize(currentType, MF_MT_FRAME_SIZE, &w, &h))) {
            m_width = static_cast<int>(w);
            m_height = static_cast<int>(h);
        }
        UINT32 rawStride = 0;
        if (SUCCEEDED(currentType->GetUINT32(MF_MT_DEFAULT_STRIDE, &rawStride))) {
            m_impl->stride = static_cast<LONG>(rawStride);
        } else {
            LONG calcStride = 0;
            if (SUCCEEDED(MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, w, &calcStride))) {
                m_impl->stride = calcStride;
            } else {
                m_impl->stride = static_cast<LONG>(w * 4);
            }
        }
        m_impl->bottomUp = (m_impl->stride < 0);
        SafeRelease(currentType);
    }

    if (m_width <= 0 || m_height <= 0) {
        if (errorOut) *errorOut = L"Invalid camera resolution reported.";
        Close();
        return false;
    }

    m_isOpen = true;
    log::Info("Camera opened: " + std::to_string(m_width) + "x" + std::to_string(m_height) +
              " stride=" + std::to_string(m_impl->stride));
    return true;
}

bool CameraCapture::ReadFrame(FrameBGR& outFrame, int timeoutMs) {
    if (!m_isOpen || !m_impl->reader) return false;

    const ULONGLONG startTick = GetTickCount64();
    while (true) {
        DWORD streamIdx = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        IMFSample* sample = nullptr;

        HRESULT hr = m_impl->reader->ReadSample(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
            0, &streamIdx, &flags, &timestamp, &sample);

        if (FAILED(hr)) {
            SafeRelease(sample);
            return false;
        }

        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            IMFMediaType* currentType = nullptr;
            if (SUCCEEDED(m_impl->reader->GetCurrentMediaType(
                    static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &currentType)) && currentType) {
                UINT32 w = 0, h = 0;
                if (SUCCEEDED(MFGetAttributeSize(currentType, MF_MT_FRAME_SIZE, &w, &h))) {
                    m_width = static_cast<int>(w);
                    m_height = static_cast<int>(h);
                }
                UINT32 rawStride = 0;
                if (SUCCEEDED(currentType->GetUINT32(MF_MT_DEFAULT_STRIDE, &rawStride))) {
                    m_impl->stride = static_cast<LONG>(rawStride);
                    m_impl->bottomUp = (m_impl->stride < 0);
                }
                SafeRelease(currentType);
            }
        }

        if (!sample) {
            if (GetTickCount64() - startTick >= static_cast<ULONGLONG>(timeoutMs)) {
                return false;
            }
            Sleep(5);
            continue;
        }

        IMFMediaBuffer* buf = nullptr;
        hr = sample->ConvertToContiguousBuffer(&buf);
        if (FAILED(hr) || !buf) {
            SafeRelease(buf);
            SafeRelease(sample);
            return false;
        }

        BYTE* data = nullptr;
        DWORD maxLen = 0, curLen = 0;
        hr = buf->Lock(&data, &maxLen, &curLen);
        if (SUCCEEDED(hr) && data && curLen > 0) {
            const int w = m_width;
            const int h = m_height;
            const LONG absStride = std::abs(m_impl->stride);
            const size_t minRowBytes = static_cast<size_t>(w) * 4;
            const LONG effectiveStride = (absStride >= static_cast<LONG>(minRowBytes))
                ? absStride
                : static_cast<LONG>(minRowBytes);

            if (static_cast<size_t>(effectiveStride) * static_cast<size_t>(h) <= curLen) {
                outFrame.width = w;
                outFrame.height = h;
                outFrame.data.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 3);

                for (int y = 0; y < h; ++y) {
                    const int srcY = m_impl->bottomUp ? (h - 1 - y) : y;
                    const BYTE* srcRow = data + static_cast<size_t>(srcY) * static_cast<size_t>(effectiveStride);
                    uint8_t* dstRow = outFrame.data.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 3;
                    for (int x = 0; x < w; ++x) {
                        // RGB32 in memory on little-endian Windows is B, G, R, X
                        dstRow[x * 3 + 0] = srcRow[x * 4 + 0];
                        dstRow[x * 3 + 1] = srcRow[x * 4 + 1];
                        dstRow[x * 3 + 2] = srcRow[x * 4 + 2];
                    }
                }
                buf->Unlock();
                SafeRelease(buf);
                SafeRelease(sample);
                return true;
            }
            buf->Unlock();
        }

        SafeRelease(buf);
        SafeRelease(sample);

        if (GetTickCount64() - startTick >= static_cast<ULONGLONG>(timeoutMs)) {
            return false;
        }
    }
}

void CameraCapture::Close() {
    m_isOpen = false;
    if (m_impl) {
        SafeRelease(m_impl->reader);
        if (m_impl->source) {
            m_impl->source->Shutdown();
            SafeRelease(m_impl->source);
        }
        m_impl->stride = 0;
        m_impl->bottomUp = false;
    }
    m_width = 0;
    m_height = 0;
}

} // namespace winhowdy
