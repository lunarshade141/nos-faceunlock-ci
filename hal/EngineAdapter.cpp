#include "EngineAdapter.h"
#include "CameraCapture.h"
#include <android/log.h>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect/face.hpp>
#include <unistd.h>

#define ETAG "facehal_sense"
#define ELOGI(...) __android_log_print(ANDROID_LOG_INFO, ETAG, __VA_ARGS__)
#define ELOGE(...) __android_log_print(ANDROID_LOG_ERROR, ETAG, __VA_ARGS__)

namespace nport::face {

struct EngineAdapter::Impl {
    cv::Ptr<cv::FaceDetectorYN> detector;
    cv::Ptr<cv::FaceRecognizerSF> recognizer;
};

EngineAdapter::EngineAdapter() : store_("/data/misc/face_sense") {}

EngineAdapter::~EngineAdapter() {
    unload();
}

bool EngineAdapter::loadOnDemand(const char* /*unused*/) {
    if (loaded_) return true;
    if (access(kDetectorModel, R_OK) != 0 || access(kRecognizerModel, R_OK) != 0) {
        ELOGE("models missing/unreadable: det=%d rec=%d", access(kDetectorModel, R_OK), access(kRecognizerModel, R_OK));
        return false;
    }
    try {
        auto* p = new Impl();
        p->detector = cv::FaceDetectorYN::create(kDetectorModel, "", cv::Size(320, 240), 0.55f, 0.3f, 5);
        p->recognizer = cv::FaceRecognizerSF::create(kRecognizerModel, "");
        if (!p->detector || !p->recognizer) {
            ELOGE("FaceDetectorYN/FaceRecognizerSF create returned null");
            delete p;
            return false;
        }
        impl_ = p;
        loaded_ = true;
        ELOGI("models loaded OK (YuNet + SFace)");
        return true;
    } catch (const std::exception& e) {
        ELOGE("model load exception: %s", e.what());
        unload();
        return false;
    } catch (...) {
        ELOGE("model load unknown exception");
        unload();
        return false;
    }
}

void EngineAdapter::unload() {
    if (impl_) {
        delete impl_;
        impl_ = nullptr;
    }
    loaded_ = false;
}

static bool extractEmbedding(cv::FaceDetectorYN& detector,
                             cv::FaceRecognizerSF& recognizer,
                             const CapturedFrame& frame,
                             std::vector<float>& out_emb,
                             std::string& out_err) {
    if (!frame.ok || frame.rgb.empty() || frame.width <= 0 || frame.height <= 0) {
        out_err = frame.error.empty() ? "invalid camera frame" : frame.error;
        return false;
    }
    cv::Mat rgb(frame.height, frame.width, CV_8UC3, const_cast<uint8_t*>(frame.rgb.data()));
    cv::Mat bgr;
    cv::cvtColor(rgb, bgr, cv::COLOR_RGB2BGR);
    double meanLuma = cv::mean(bgr)[0];
    ELOGI("frame %dx%d meanB=%.1f", bgr.cols, bgr.rows, meanLuma);

    // Front camera sensors on many devices (incl. onclite) are rotated 270 deg (ROTATE_90_COUNTERCLOCKWISE).
    // Downscale 2x for YuNet (~4x faster on Cortex-A53), then rescale bbox+landmarks for full-res SFace alignCrop.
    const int rots[] = {cv::ROTATE_90_COUNTERCLOCKWISE, cv::ROTATE_90_CLOCKWISE, -1, cv::ROTATE_180};
    constexpr float kDetScale = 0.5f;
    constexpr float kInvScale = 1.0f / kDetScale;
    cv::Mat bestBgr, faces;
    int foundRot = -99;
    for (int r : rots) {
        cv::Mat cand;
        if (r < 0) cand = bgr;
        else cv::rotate(bgr, cand, r);
        cv::Mat small;
        cv::resize(cand, small, cv::Size(), kDetScale, kDetScale, cv::INTER_LINEAR);
        detector.setInputSize(small.size());
        detector.detect(small, faces);
        if (faces.rows >= 1) {
            for (int row = 0; row < faces.rows; ++row) {
                for (int col = 0; col < 14; ++col) {
                    faces.at<float>(row, col) *= kInvScale;
                }
            }
            bestBgr = cand;
            foundRot = r;
            break;
        }
    }
    if (bestBgr.empty() || faces.rows < 1) {
        out_err = "no face detected (tried 4 orientations)";
        ELOGE("%s", out_err.c_str());
        return false;
    }
    ELOGI("face detected rot=%d rows=%d score=%.3f", foundRot, faces.rows, faces.at<float>(0, 14));

    cv::Mat aligned, feat;
    recognizer.alignCrop(bestBgr, faces.row(0), aligned);
    recognizer.feature(aligned, feat);
    if (feat.empty() || feat.type() != CV_32F) {
        out_err = "failed to compute face embedding";
        return false;
    }
    cv::Mat flat = feat.reshape(1, 1);
    out_emb.assign(flat.ptr<float>(0), flat.ptr<float>(0) + flat.cols);
    return !out_emb.empty();
}

EngineResult EngineAdapter::enroll(int32_t user_id, const std::atomic<bool>* canceled) {
    if (!loaded_ || !impl_) return {false, false, -1, -1.0f, "face engine models not loaded"};
    CapturedFrame frame = CameraCapture::captureFrontFrame(640, 480, 2500, canceled);
    if (!frame.ok) return {false, false, -1, -1.0f, frame.error};

    std::vector<float> emb;
    std::string err;
    try {
        if (!extractEmbedding(*impl_->detector, *impl_->recognizer, frame, emb, err)) {
            return {false, false, -1, -1.0f, err};
        }
    } catch (...) {
        return {false, false, -1, -1.0f, "inference exception during enroll"};
    }

    FaceTemplate tpl;
    tpl.enrollment_id = 1;  // maxEnrollmentsPerUser = 1
    tpl.embedding = std::move(emb);
    if (!store_.save(user_id, tpl)) {
        return {false, false, -1, -1.0f, "failed to save embedding template"};
    }
    return {true, true, tpl.enrollment_id, 1.0f, {}};
}

EngineResult EngineAdapter::authenticate(int32_t user_id, const std::atomic<bool>* canceled) {
    if (!loaded_ || !impl_) return {false, false, -1, -1.0f, "face engine models not loaded"};
    auto templates = store_.loadAll(user_id);
    if (templates.empty()) {
        return {true, false, -1, -1.0f, "no enrolled face"};
    }

    CapturedFrame frame = CameraCapture::captureFrontFrame(640, 480, 2500, canceled);
    if (!frame.ok) return {false, false, -1, -1.0f, frame.error};

    std::vector<float> emb;
    std::string err;
    try {
        if (!extractEmbedding(*impl_->detector, *impl_->recognizer, frame, emb, err)) {
            return {true, false, -1, -1.0f, err};
        }
    } catch (...) {
        return {false, false, -1, -1.0f, "inference exception during auth"};
    }

    float best_score = -1.0f;
    int32_t best_id = -1;
    for (const auto& t : templates) {
        float s = TemplateStore::cosineSimilarity(emb, t.embedding);
        if (s > best_score) {
            best_score = s;
            best_id = t.enrollment_id;
        }
    }
    bool matched = (best_id >= 0 && best_score >= kCosineThreshold);
    ELOGI("auth score=%.3f thresh=%.3f matched=%d", best_score, kCosineThreshold, matched ? 1 : 0);
    return {true, matched, matched ? best_id : -1, best_score, matched ? "" : "below threshold"};
}

std::vector<int32_t> EngineAdapter::enumerate(int32_t user_id) const {
    return store_.listIds(user_id);
}

bool EngineAdapter::remove(int32_t user_id, int32_t enrollment_id) {
    return store_.remove(user_id, enrollment_id);
}

}  // namespace nport::face
