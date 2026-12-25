#pragma once
#include <cstdint>
#include <string>

namespace nport::face {

// Clean dlopen() seam for a local-only face recognition engine
// (e.g. Megvii libs placed in /system_ext/lib64/ locally, NEVER in CI).
// All processing runs strictly on-device with zero network access.
struct EngineResult {
    bool ok = false;
    bool matched = false;
    int32_t enrollment_id = -1;
    std::string error;
};

class EngineAdapter {
public:
    EngineAdapter() = default;
    ~EngineAdapter();

    bool loadOnDemand(const char* lib_path);
    void unload();
    bool isLoaded() const { return handle_ != nullptr; }

    EngineResult enroll(int32_t user_id);
    EngineResult authenticate(int32_t user_id);
    bool remove(int32_t user_id, int32_t enrollment_id);

private:
    void* handle_ = nullptr;
};

}  // namespace nport::face
