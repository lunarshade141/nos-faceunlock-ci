#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace nport::face {

struct CapturedFrame {
    bool ok = false;
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> rgb;  // tightly packed RGB888 (width * height * 3)
    std::string error;
};

// On-demand front-camera capture using NDK Camera2 (libcamera2ndk + libmediandk).
// Always closes ACameraCaptureSession, ACameraDevice, and AImageReader before returning
// so Aperture and other camera apps are never blocked.
class CameraCapture {
public:
    static CapturedFrame captureFrontFrame(int32_t width = 640,
                                           int32_t height = 480,
                                           int32_t timeout_ms = 2500,
                                           const std::atomic<bool>* canceled = nullptr);
};

}  // namespace nport::face
