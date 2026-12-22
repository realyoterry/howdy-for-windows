#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace winhowdy {

struct CameraDevice {
    int index = 0;
    std::wstring friendlyName;
    std::wstring symbolicLink;
};

struct FrameBGR {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> data; // 3 bytes per pixel (B, G, R), top-down

    bool empty() const { return width <= 0 || height <= 0 || data.empty(); }
};

class CameraCapture {
public:
    CameraCapture();
    ~CameraCapture();

    CameraCapture(const CameraCapture&) = delete;
    CameraCapture& operator=(const CameraCapture&) = delete;

    static std::vector<CameraDevice> EnumerateCameras();

    // Opens the specified RGB camera (or index 0 default) using Windows Media Foundation.
    // Requests a fast lightweight resolution (~640x480) for speed and low memory.
    bool Open(int cameraIndex = 0,
              const std::string& preferredSymbolicLink = "",
              int targetWidth = 640,
              int targetHeight = 480,
              std::wstring* errorOut = nullptr);

    // Captures a single top-down BGR24 frame. Returns false on transient timeout or error.
    bool ReadFrame(FrameBGR& outFrame, int timeoutMs = 1500);

    // Immediately stops streaming and releases the camera hardware.
    void Close();

    bool IsOpen() const { return m_isOpen; }
    int Width() const { return m_width; }
    int Height() const { return m_height; }
    std::wstring ActiveCameraName() const { return m_activeName; }

private:
    struct Impl;
    Impl* m_impl = nullptr;
    bool m_isOpen = false;
    int m_width = 0;
    int m_height = 0;
    std::wstring m_activeName;
};

} // namespace winhowdy
