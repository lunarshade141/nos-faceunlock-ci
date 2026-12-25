#pragma once
#include "TemplateStore.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace nport::face {

// Callback for multi-step guided enrollment:
// - acquired: AOSP AcquiredInfo integer (1=GOOD, 3=TOO_BRIGHT, 4=TOO_DARK, 5=TOO_CLOSE,
//   6=TOO_FAR, 7=TOO_HIGH, 8=TOO_LOW, 9=TOO_RIGHT, 10=TOO_LEFT, 12=NOT_DETECTED)
// - progress_remaining: >= 0 to report enrollment progress step, or -1 for guidance only
using EnrollStepCallback = std::function<void(int32_t acquired, int32_t progress_remaining)>;

struct EngineResult {
    bool ok = false;
    bool matched = false;
    int32_t enrollment_id = -1;
    float score = -1.0f;
    std::string error;
};

// Open-source on-device face engine using OpenCV Zoo YuNet (MIT) + SFace (Apache 2.0).
// - Opens front camera on demand via CameraCapture and closes immediately.
// - Stores ONLY 128-D float embedding vectors via TemplateStore (never raw face images).
// - Zero network access, zero proprietary blobs.
class EngineAdapter {
public:
    static constexpr const char* kDetectorModel = "/system/system_ext/etc/face_sense/face_detection_yunet_2023mar.onnx";
    static constexpr const char* kRecognizerModel = "/system/system_ext/etc/face_sense/face_recognition_sface_2021dec.onnx";
    static constexpr float kCosineThreshold = 0.363f;  // Official OpenCV SFace cosine threshold

    EngineAdapter();
    ~EngineAdapter();

    bool loadOnDemand(const char* /*unused*/ = nullptr);
    void unload();
    bool isLoaded() const { return loaded_; }

    EngineResult enroll(int32_t user_id,
                        const std::atomic<bool>* canceled = nullptr,
                        const EnrollStepCallback& on_step = nullptr);
    EngineResult authenticate(int32_t user_id, const std::atomic<bool>* canceled = nullptr);
    std::vector<int32_t> enumerate(int32_t user_id) const;
    bool remove(int32_t user_id, int32_t enrollment_id);

private:
    bool loaded_ = false;
    TemplateStore store_;
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace nport::face
