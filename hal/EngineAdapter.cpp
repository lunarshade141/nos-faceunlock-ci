#include "EngineAdapter.h"
#include "CameraCapture.h"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect/face.hpp>
#include <unistd.h>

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
        return false;
    }
    try {
        auto* p = new Impl();
        p->detector = cv::FaceDetectorYN::create(kDetectorModel, "", cv::Size(320, 240), 0.7f, 0.3f, 5);
        p->recognizer = cv::FaceRecognizerSF::create(kRecognizerModel, "");
        if (!p->detector || !p->recognizer) {
            delete p;
            return false;
        }
        impl_ = p;
        loaded_ = true;
        return true;
    } catch (...) {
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
    detector.setInputSize(bgr.size());

    cv::Mat faces;
    detector.detect(bgr, faces);
    if (faces.rows < 1) {
        out_err = "no face detected";
        return false;
    }

    cv::Mat aligned, feat;
    recognizer.alignCrop(bgr, faces.row(0), aligned);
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
    return {true, matched, matched ? best_id : -1, best_score, matched ? "" : "below threshold"};
}

std::vector<int32_t> EngineAdapter::enumerate(int32_t user_id) const {
    return store_.listIds(user_id);
}

bool EngineAdapter::remove(int32_t user_id, int32_t enrollment_id) {
    return store_.remove(user_id, enrollment_id);
}

}  // namespace nport::face
