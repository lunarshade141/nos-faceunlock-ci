#include "EngineAdapter.h"
#include "CameraCapture.h"
#include <android/log.h>
#include <cmath>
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

// AOSP AcquiredInfo constants (match hardware/interfaces/biometrics/face/AcquiredInfo.aidl)
static constexpr int32_t kAcqGood = 1;
static constexpr int32_t kAcqTooBright = 3;
static constexpr int32_t kAcqTooDark = 4;
static constexpr int32_t kAcqTooClose = 5;
static constexpr int32_t kAcqTooFar = 6;
static constexpr int32_t kAcqTooHigh = 7;
static constexpr int32_t kAcqTooLow = 8;
static constexpr int32_t kAcqTooRight = 9;
static constexpr int32_t kAcqTooLeft = 10;
static constexpr int32_t kAcqNotDetected = 12;

static bool extractEmbedding(cv::FaceDetectorYN& detector,
                             cv::FaceRecognizerSF& recognizer,
                             const CapturedFrame& frame,
                             std::vector<float>& out_emb,
                             int32_t& out_guidance,
                             std::string& out_err) {
    out_guidance = kAcqNotDetected;
    if (!frame.ok || frame.rgb.empty() || frame.width <= 0 || frame.height <= 0) {
        out_err = frame.error.empty() ? "invalid camera frame" : frame.error;
        return false;
    }
    cv::Mat rgb(frame.height, frame.width, CV_8UC3, const_cast<uint8_t*>(frame.rgb.data()));
    cv::Mat bgr;
    cv::cvtColor(rgb, bgr, cv::COLOR_RGB2BGR);
    double meanLuma = cv::mean(bgr)[0];
    ELOGI("frame %dx%d meanB=%.1f", bgr.cols, bgr.rows, meanLuma);

    if (meanLuma < 35.0) {
        out_guidance = kAcqTooDark;
        out_err = "too dark";
        return false;
    }
    if (meanLuma > 240.0) {
        out_guidance = kAcqTooBright;
        out_err = "too bright";
        return false;
    }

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
        out_guidance = kAcqNotDetected;
        out_err = "no face detected (tried 4 orientations)";
        ELOGE("%s", out_err.c_str());
        return false;
    }
    float bx = faces.at<float>(0, 0);
    float by = faces.at<float>(0, 1);
    float bw = faces.at<float>(0, 2);
    float bh = faces.at<float>(0, 3);
    float fw = static_cast<float>(bestBgr.cols);
    float fh = static_cast<float>(bestBgr.rows);
    float cx = (bx + bw * 0.5f) / fw;
    float cy = (by + bh * 0.5f) / fh;
    float areaRatio = (bw * bh) / (fw * fh);
    ELOGI("face detected rot=%d rows=%d score=%.3f cx=%.2f cy=%.2f area=%.2f",
          foundRot, faces.rows, faces.at<float>(0, 14), cx, cy, areaRatio);

    // Alignment guidance for enrollment UX (auth accepts any reasonable framing)
    if (areaRatio < 0.05f) out_guidance = kAcqTooFar;
    else if (areaRatio > 0.65f) out_guidance = kAcqTooClose;
    else if (cx < 0.25f) out_guidance = kAcqTooLeft;
    else if (cx > 0.75f) out_guidance = kAcqTooRight;
    else if (cy < 0.22f) out_guidance = kAcqTooHigh;
    else if (cy > 0.78f) out_guidance = kAcqTooLow;
    else out_guidance = kAcqGood;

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

EngineResult EngineAdapter::enroll(int32_t user_id,
                                   const std::atomic<bool>* canceled,
                                   const EnrollStepCallback& on_step) {
    if (!loaded_ || !impl_) return {false, false, -1, -1.0f, "face engine models not loaded"};

    constexpr int kTargetSamples = 3;
    constexpr int kMaxAttempts = 12;
    std::vector<float> sum_emb;
    int good_samples = 0;
    std::string last_err = "no face detected";

    for (int attempt = 0; attempt < kMaxAttempts && good_samples < kTargetSamples; ++attempt) {
        if (canceled && canceled->load()) return {false, false, -1, -1.0f, "canceled"};

        CapturedFrame frame = CameraCapture::captureFrontFrame(640, 480, 2000, canceled);
        if (!frame.ok) {
            last_err = frame.error;
            if (canceled && canceled->load()) return {false, false, -1, -1.0f, "canceled"};
            if (on_step) on_step(kAcqNotDetected, -1);
            continue;
        }

        std::vector<float> emb;
        int32_t guidance = kAcqNotDetected;
        std::string err;
        try {
            if (!extractEmbedding(*impl_->detector, *impl_->recognizer, frame, emb, guidance, err)) {
                last_err = err;
                if (on_step) on_step(guidance, -1);
                usleep(250000);
                continue;
            }
        } catch (...) {
            return {false, false, -1, -1.0f, "inference exception during enroll"};
        }

        // For enrollment, require reasonably centered/sized face when possible (allow fallback on later attempts)
        if (guidance != kAcqGood && attempt < kMaxAttempts - 3) {
            if (on_step) on_step(guidance, -1);
            usleep(250000);
            continue;
        }

        if (sum_emb.empty()) sum_emb.assign(emb.size(), 0.0f);
        if (sum_emb.size() == emb.size()) {
            for (size_t i = 0; i < emb.size(); ++i) sum_emb[i] += emb[i];
        }
        good_samples++;
        int32_t remaining = kTargetSamples - good_samples;
        ELOGI("enroll sample %d/%d remaining=%d guidance=%d", good_samples, kTargetSamples, remaining, guidance);
        if (on_step) on_step(kAcqGood, remaining);
        if (remaining > 0) usleep(350000);
    }

    if (good_samples <= 0 || sum_emb.empty()) {
        return {false, false, -1, -1.0f, last_err};
    }

    // Average and L2-normalize the multi-sample embedding for stronger auth stability
    double norm_sq = 0.0;
    for (float& v : sum_emb) {
        v /= static_cast<float>(good_samples);
        norm_sq += static_cast<double>(v) * static_cast<double>(v);
    }
    double norm = std::sqrt(norm_sq);
    if (norm > 1e-6) {
        for (float& v : sum_emb) v = static_cast<float>(v / norm);
    }

    FaceTemplate tpl;
    tpl.enrollment_id = 1;  // maxEnrollmentsPerUser = 1
    tpl.embedding = std::move(sum_emb);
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
    int32_t guidance = kAcqNotDetected;
    std::string err;
    try {
        if (!extractEmbedding(*impl_->detector, *impl_->recognizer, frame, emb, guidance, err)) {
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
