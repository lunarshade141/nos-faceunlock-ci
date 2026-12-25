#include "PlatformBinder.h"
#include "SessionLogic.h"
#include <android/log.h>
#include <aidl/android/hardware/biometrics/face/AcquiredInfo.h>
#include <aidl/android/hardware/biometrics/face/BaseFrame.h>
#include <aidl/android/hardware/biometrics/face/BnFace.h>
#include <aidl/android/hardware/biometrics/face/BnSession.h>
#include <aidl/android/hardware/biometrics/face/EnrollmentFrame.h>
#include <aidl/android/hardware/biometrics/face/EnrollmentStage.h>
#include <aidl/android/hardware/biometrics/face/EnrollmentType.h>
#include <aidl/android/hardware/biometrics/face/Error.h>
#include <aidl/android/hardware/biometrics/face/FaceSensorType.h>
#include <aidl/android/hardware/biometrics/face/Feature.h>
#include <aidl/android/hardware/biometrics/face/ISessionCallback.h>
#include <aidl/android/hardware/biometrics/face/SensorProps.h>
#include <aidl/android/hardware/biometrics/common/CommonProps.h>
#include <aidl/android/hardware/biometrics/common/BnCancellationSignal.h>
#include <aidl/android/hardware/biometrics/common/ICancellationSignal.h>
#include <aidl/android/hardware/biometrics/common/SensorStrength.h>
#include <memory>
#include <string>
#include <vector>

#define LOG_TAG "facehal_sense"
#define ALOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define ALOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

using aidl::android::hardware::biometrics::common::CommonProps;
using aidl::android::hardware::biometrics::common::ICancellationSignal;
using aidl::android::hardware::biometrics::common::OperationContext;
using aidl::android::hardware::biometrics::common::SensorStrength;
using aidl::android::hardware::biometrics::face::AcquiredInfo;
using aidl::android::hardware::biometrics::face::BaseFrame;
using aidl::android::hardware::biometrics::face::BnFace;
using aidl::android::hardware::biometrics::face::BnSession;
using aidl::android::hardware::biometrics::face::EnrollmentFrame;
using aidl::android::hardware::biometrics::face::EnrollmentStage;
using aidl::android::hardware::biometrics::face::EnrollmentStageConfig;
using aidl::android::hardware::biometrics::face::EnrollmentType;
using aidl::android::hardware::biometrics::face::Error;
using aidl::android::hardware::biometrics::face::FaceSensorType;
using aidl::android::hardware::biometrics::face::Feature;
using aidl::android::hardware::biometrics::face::ISession;
using aidl::android::hardware::biometrics::face::ISessionCallback;
using aidl::android::hardware::biometrics::face::SensorProps;
using aidl::android::hardware::common::NativeHandle;
using aidl::android::hardware::keymaster::HardwareAuthToken;
using ndk::ScopedAStatus;

namespace {

class CancelSignal final : public aidl::android::hardware::biometrics::common::BnCancellationSignal {
public:
    explicit CancelSignal(std::shared_ptr<nport::face::SessionLogic> logic) : logic_(std::move(logic)) {}
    ScopedAStatus cancel() override {
        if (logic_) logic_->cancel();
        return ScopedAStatus::ok();
    }
private:
    std::shared_ptr<nport::face::SessionLogic> logic_;
};

class SenseSession final : public BnSession {
public:
    SenseSession(int32_t user_id, std::shared_ptr<ISessionCallback> cb)
        : user_id_(user_id), cb_(std::move(cb)), logic_(std::make_shared<nport::face::SessionLogic>()) {}

    ScopedAStatus generateChallenge() override {
        int64_t ch = 0;
        logic_->generateChallenge(ch);
        if (cb_) cb_->onChallengeGenerated(ch);
        return ScopedAStatus::ok();
    }

    ScopedAStatus revokeChallenge(int64_t challenge) override {
        if (cb_) cb_->onChallengeRevoked(challenge);
        return ScopedAStatus::ok();
    }

    ScopedAStatus getEnrollmentConfig(EnrollmentType /*type*/, std::vector<EnrollmentStageConfig>* out) override {
        out->clear();
        return ScopedAStatus::ok();
    }

    ScopedAStatus enroll(const HardwareAuthToken& /*hat*/, EnrollmentType /*type*/,
                         const std::vector<Feature>& /*features*/,
                         const std::optional<NativeHandle>& preview,
                         std::shared_ptr<ICancellationSignal>* out) override {
        *out = ndk::SharedRefBase::make<CancelSignal>(logic_);
        ALOGI("enroll start user=%d preview_present=%d", user_id_, preview.has_value() ? 1 : 0);
        int32_t last_reported_remaining = -1;
        auto on_step = [this, &last_reported_remaining](int32_t acquired, int32_t remaining) {
            if (!cb_) return;
            if (acquired >= 0) {
                EnrollmentFrame ef{};
                ef.cell = std::nullopt;
                ef.stage = (remaining >= 0) ? EnrollmentStage::HOLD_STILL_IN_CENTER : EnrollmentStage::WAITING_FOR_CENTERING;
                ef.data.acquiredInfo = static_cast<AcquiredInfo>(acquired);
                ef.data.vendorCode = 0;
                ef.data.pan = 0.0f;
                ef.data.tilt = 0.0f;
                ef.data.distance = 0.0f;
                ef.data.isCancellable = false;
                cb_->onEnrollmentFrame(ef);
            }
            if (remaining > 0) {
                last_reported_remaining = remaining;
                cb_->onEnrollmentProgress(1, remaining);
            }
        };
        auto r = logic_->enroll(user_id_, on_step);
        ALOGI("enroll user=%d outcome=%d id=%d msg=%s", user_id_, static_cast<int>(r.outcome), r.enrollment_id, r.message.c_str());
        if (cb_) {
            switch (r.outcome) {
                case nport::face::SessionLogic::Outcome::OK:
                    cb_->onEnrollmentProgress(r.enrollment_id, 0);
                    break;
                case nport::face::SessionLogic::Outcome::ERROR_CANCELED:
                    cb_->onError(Error::CANCELED, 0);
                    break;
                case nport::face::SessionLogic::Outcome::ERROR_TIMEOUT:
                    cb_->onError(Error::TIMEOUT, 0);
                    break;
                default:
                    cb_->onError(Error::UNABLE_TO_PROCESS, 0);
                    break;
            }
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus authenticate(int64_t /*opId*/, std::shared_ptr<ICancellationSignal>* out) override {
        *out = ndk::SharedRefBase::make<CancelSignal>(logic_);
        auto r = logic_->authenticate(user_id_);
        ALOGI("auth user=%d outcome=%d id=%d msg=%s", user_id_, static_cast<int>(r.outcome), r.enrollment_id, r.message.c_str());
        if (cb_) {
            switch (r.outcome) {
                case nport::face::SessionLogic::Outcome::OK: {
                    HardwareAuthToken tok{};
                    cb_->onAuthenticationSucceeded(r.enrollment_id, tok);
                    break;
                }
                case nport::face::SessionLogic::Outcome::FAILED_NO_MATCH:
                    cb_->onAuthenticationFailed();
                    break;
                case nport::face::SessionLogic::Outcome::ERROR_LOCKOUT_TEMP:
                    cb_->onLockoutTimed(r.lockout_ms);
                    break;
                case nport::face::SessionLogic::Outcome::ERROR_LOCKOUT_PERM:
                    cb_->onLockoutPermanent();
                    break;
                case nport::face::SessionLogic::Outcome::ERROR_CANCELED:
                    cb_->onError(Error::CANCELED, 0);
                    break;
                case nport::face::SessionLogic::Outcome::ERROR_TIMEOUT:
                    cb_->onError(Error::TIMEOUT, 0);
                    break;
                default:
                    cb_->onError(Error::UNABLE_TO_PROCESS, 0);
                    break;
            }
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus detectInteraction(std::shared_ptr<ICancellationSignal>* out) override {
        *out = ndk::SharedRefBase::make<CancelSignal>(logic_);
        if (cb_) cb_->onError(Error::UNABLE_TO_PROCESS, 0);
        return ScopedAStatus::ok();
    }

    ScopedAStatus enumerateEnrollments() override {
        auto ids = logic_->enumerateEnrollments(user_id_);
        if (cb_) cb_->onEnrollmentsEnumerated(ids);
        return ScopedAStatus::ok();
    }

    ScopedAStatus removeEnrollments(const std::vector<int32_t>& ids) override {
        logic_->removeEnrollments(user_id_, ids);
        if (cb_) cb_->onEnrollmentsRemoved(ids);
        return ScopedAStatus::ok();
    }

    ScopedAStatus getFeatures() override {
        if (cb_) cb_->onFeaturesRetrieved({});
        return ScopedAStatus::ok();
    }

    ScopedAStatus setFeature(const HardwareAuthToken& /*hat*/, Feature feature, bool /*enabled*/) override {
        if (cb_) cb_->onFeatureSet(feature);
        return ScopedAStatus::ok();
    }

    ScopedAStatus getAuthenticatorId() override {
        // WEAK biometric: authenticatorId is always 0 (never used for keystore/payments).
        if (cb_) cb_->onAuthenticatorIdRetrieved(0);
        return ScopedAStatus::ok();
    }

    ScopedAStatus invalidateAuthenticatorId() override {
        if (cb_) cb_->onAuthenticatorIdInvalidated(0);
        return ScopedAStatus::ok();
    }

    ScopedAStatus resetLockout(const HardwareAuthToken& /*hat*/) override {
        logic_->resetLockout();
        if (cb_) cb_->onLockoutCleared();
        return ScopedAStatus::ok();
    }

    ScopedAStatus close() override {
        logic_->close();
        if (cb_) cb_->onSessionClosed();
        return ScopedAStatus::ok();
    }

    ScopedAStatus authenticateWithContext(int64_t opId, const OperationContext& /*ctx*/,
                                          std::shared_ptr<ICancellationSignal>* out) override {
        return authenticate(opId, out);
    }

    ScopedAStatus enrollWithContext(const HardwareAuthToken& hat, EnrollmentType type,
                                    const std::vector<Feature>& features,
                                    const std::optional<NativeHandle>& preview,
                                    const OperationContext& /*ctx*/,
                                    std::shared_ptr<ICancellationSignal>* out) override {
        return enroll(hat, type, features, preview, out);
    }

    ScopedAStatus detectInteractionWithContext(const OperationContext& /*ctx*/,
                                               std::shared_ptr<ICancellationSignal>* out) override {
        return detectInteraction(out);
    }

    ScopedAStatus onContextChanged(const OperationContext& /*ctx*/) override {
        return ScopedAStatus::ok();
    }

private:
    int32_t user_id_;
    std::shared_ptr<ISessionCallback> cb_;
    std::shared_ptr<nport::face::SessionLogic> logic_;
};

class SenseFace final : public BnFace {
public:
    ScopedAStatus getSensorProps(std::vector<SensorProps>* out) override {
        SensorProps p{};
        p.commonProps.sensorId = 1;
        p.commonProps.sensorStrength = SensorStrength::WEAK;  // Honest Class 2 convenience only
        p.commonProps.maxEnrollmentsPerUser = 1;
        p.sensorType = FaceSensorType::RGB;
        p.supportsDetectInteraction = false;
        p.halControlsPreview = false;
        out->push_back(p);
        return ScopedAStatus::ok();
    }

    ScopedAStatus createSession(int32_t /*sensorId*/, int32_t userId,
                                const std::shared_ptr<ISessionCallback>& cb,
                                std::shared_ptr<ISession>* out) override {
        *out = ndk::SharedRefBase::make<SenseSession>(userId, cb);
        return ScopedAStatus::ok();
    }
};

}  // namespace

int main() {
    nport::face::platformSetThreadPoolMaxThreadCount(2);
    nport::face::platformStartThreadPool();

    auto service = ndk::SharedRefBase::make<SenseFace>();
    ndk::SpAIBinder binder = service->asBinder();
    nport::face::platformMarkVintfStability(binder.get());

    const std::string instance = std::string(SenseFace::descriptor) + "/default";
    binder_status_t st = nport::face::platformAddService(binder.get(), instance.c_str());
    if (st != STATUS_OK) {
        ALOGE("Failed to register %s: status=%d", instance.c_str(), st);
        return 1;
    }
    ALOGI("Registered %s (SensorStrength::WEAK)", instance.c_str());
    nport::face::platformJoinThreadPool();
    return 0;
}
