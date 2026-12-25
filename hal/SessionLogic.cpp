#include "SessionLogic.h"
#include <algorithm>
#include <random>

namespace nport::face {

void SessionLogic::cancel() {
    // Only set the atomic flag; never unload engine_ without holding mu_ (race/UAF).
    canceled_.store(true);
}

SessionLogic::CallResult SessionLogic::generateChallenge(int64_t& out_challenge) {
    std::lock_guard<std::mutex> lock(mu_);
    std::random_device rd;
    out_challenge = (static_cast<int64_t>(rd()) << 32) ^ static_cast<int64_t>(rd());
    active_challenge_ = out_challenge;
    return {Outcome::OK, -1, 0, {}};
}

SessionLogic::CallResult SessionLogic::enroll(int32_t user_id, const EnrollStepCallback& on_step) {
    canceled_.store(false);
    std::lock_guard<std::mutex> lock(mu_);
    if (canceled_.load()) return {Outcome::ERROR_CANCELED, -1, 0, "canceled"};
    if (!engine_.loadOnDemand()) {
        return {Outcome::ERROR_UNABLE_TO_PROCESS, -1, 0, "face models not installed"};
    }
    auto start = std::chrono::steady_clock::now();
    EngineResult r = engine_.enroll(user_id, &canceled_, on_step);
    if (canceled_.load()) return {Outcome::ERROR_CANCELED, -1, 0, "canceled"};
    if (std::chrono::steady_clock::now() - start > kEnrollTimeout) {
        return {Outcome::ERROR_TIMEOUT, -1, 0, "enroll timeout"};
    }
    if (!r.ok || r.enrollment_id < 0) {
        return {Outcome::ERROR_UNABLE_TO_PROCESS, -1, 0, r.error};
    }
    enrollments_ = engine_.enumerate(user_id);
    return {Outcome::OK, r.enrollment_id, 0, {}};
}

SessionLogic::CallResult SessionLogic::authenticate(int32_t user_id) {
    canceled_.store(false);
    std::lock_guard<std::mutex> lock(mu_);
    if (permanent_lockout_) {
        return {Outcome::ERROR_LOCKOUT_PERM, -1, 0, "permanent lockout"};
    }
    auto now = std::chrono::steady_clock::now();
    if (now < lockout_until_) {
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(lockout_until_ - now).count();
        return {Outcome::ERROR_LOCKOUT_TEMP, -1, static_cast<int32_t>(ms), "temporary lockout"};
    }
    if (canceled_.load()) return {Outcome::ERROR_CANCELED, -1, 0, "canceled"};
    if (!engine_.loadOnDemand()) {
        return {Outcome::ERROR_UNABLE_TO_PROCESS, -1, 0, "face models not installed"};
    }
    auto start = std::chrono::steady_clock::now();
    EngineResult r = engine_.authenticate(user_id, &canceled_);
    if (canceled_.load()) return {Outcome::ERROR_CANCELED, -1, 0, "canceled"};
    if (std::chrono::steady_clock::now() - start > kAuthTimeout) {
        return {Outcome::ERROR_TIMEOUT, -1, 0, "auth timeout"};
    }
    if (!r.ok) {
        return {Outcome::ERROR_UNABLE_TO_PROCESS, -1, 0, r.error};
    }
    // Authentication succeeds ONLY on a real SFace cosine match >= 0.363.
    if (r.matched && r.enrollment_id >= 0) {
        failed_attempts_ = 0;
        lockout_until_ = {};
        return {Outcome::OK, r.enrollment_id, 0, {}};
    }
    failed_attempts_++;
    if (failed_attempts_ >= kMaxPermAttempts) {
        permanent_lockout_ = true;
        return {Outcome::ERROR_LOCKOUT_PERM, -1, 0, "permanent lockout"};
    }
    if (failed_attempts_ >= kMaxTempAttempts) {
        lockout_until_ = std::chrono::steady_clock::now() + kTempLockoutDuration;
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(kTempLockoutDuration).count();
        return {Outcome::ERROR_LOCKOUT_TEMP, -1, static_cast<int32_t>(ms), "temporary lockout"};
    }
    return {Outcome::FAILED_NO_MATCH, -1, 0, r.error};
}

std::vector<int32_t> SessionLogic::enumerateEnrollments(int32_t user_id) {
    std::lock_guard<std::mutex> lock(mu_);
    return engine_.enumerate(user_id);
}

void SessionLogic::removeEnrollments(int32_t user_id, const std::vector<int32_t>& ids) {
    std::lock_guard<std::mutex> lock(mu_);
    for (int32_t id : ids) {
        engine_.remove(user_id, id);
    }
    enrollments_ = engine_.enumerate(user_id);
    if (enrollments_.empty()) {
        engine_.unload();
    }
}

void SessionLogic::resetLockout() {
    std::lock_guard<std::mutex> lock(mu_);
    failed_attempts_ = 0;
    permanent_lockout_ = false;
    lockout_until_ = {};
}

void SessionLogic::close() {
    canceled_.store(true);
    std::lock_guard<std::mutex> lock(mu_);
    // Models stay cached in memory to avoid 500ms reload + page faults on wake;
    // removeEnrollments() unloads them immediately when the last template is deleted.
}

}  // namespace nport::face
