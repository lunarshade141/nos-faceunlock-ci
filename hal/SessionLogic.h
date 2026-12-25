#pragma once
#include "EngineAdapter.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <vector>

namespace nport::face {

// Core state machine for ISession (pure C++, testable & shared by V4 binder adapter).
// - SensorStrength::WEAK (Class 2 convenience only)
// - Authentication succeeds ONLY on a real EngineAdapter::authenticate() match
// - Never reports fake success when engine is missing or fails
// - Tracks lockout (5 fails -> 30s temp lockout, 20 fails -> permanent until resetLockout)
// - Enforces cancellation and operation timeout
class SessionLogic {
public:
    static constexpr int32_t kMaxTempAttempts = 5;
    static constexpr int32_t kMaxPermAttempts = 20;
    static constexpr auto kTempLockoutDuration = std::chrono::seconds(30);
    static constexpr auto kAuthTimeout = std::chrono::seconds(5);
    static constexpr auto kEnrollTimeout = std::chrono::seconds(15);
    static constexpr const char* kDefaultEngineLib = "/system_ext/lib64/libMegviiUnlock.so";

    enum class Outcome {
        OK,
        FAILED_NO_MATCH,
        ERROR_UNABLE_TO_PROCESS,
        ERROR_LOCKOUT_TEMP,
        ERROR_LOCKOUT_PERM,
        ERROR_CANCELED,
        ERROR_TIMEOUT,
    };

    struct CallResult {
        Outcome outcome = Outcome::ERROR_UNABLE_TO_PROCESS;
        int32_t enrollment_id = -1;
        int32_t lockout_ms = 0;
        std::string message;
    };

    void cancel();
    CallResult generateChallenge(int64_t& out_challenge);
    CallResult enroll(int32_t user_id, const EnrollStepCallback& on_step = nullptr);
    CallResult authenticate(int32_t user_id);
    std::vector<int32_t> enumerateEnrollments(int32_t user_id);
    void removeEnrollments(int32_t user_id, const std::vector<int32_t>& ids);
    void resetLockout();
    void close();

private:
    std::mutex mu_;
    std::atomic<bool> canceled_{false};
    int32_t failed_attempts_ = 0;
    bool permanent_lockout_ = false;
    std::chrono::steady_clock::time_point lockout_until_{};
    int64_t active_challenge_ = 0;
    std::vector<int32_t> enrollments_;
    EngineAdapter engine_;
};

}  // namespace nport::face
