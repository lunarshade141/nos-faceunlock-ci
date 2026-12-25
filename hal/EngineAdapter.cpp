#include "EngineAdapter.h"
#include <dlfcn.h>

namespace nport::face {

EngineAdapter::~EngineAdapter() {
    unload();
}

bool EngineAdapter::loadOnDemand(const char* lib_path) {
    if (handle_) return true;
    handle_ = dlopen(lib_path, RTLD_NOW | RTLD_LOCAL);
    return handle_ != nullptr;
}

void EngineAdapter::unload() {
    if (handle_) {
        dlclose(handle_);
        handle_ = nullptr;
    }
}

EngineResult EngineAdapter::enroll(int32_t /*user_id*/) {
    if (!handle_) return {false, false, -1, "engine library not installed"};
    // Wired locally once user supplies Megvii .so headers/symbols
    return {false, false, -1, "engine enroll not bound yet"};
}

EngineResult EngineAdapter::authenticate(int32_t /*user_id*/) {
    if (!handle_) return {false, false, -1, "engine library not installed"};
    return {false, false, -1, "engine authenticate not bound yet"};
}

bool EngineAdapter::remove(int32_t /*user_id*/, int32_t /*enrollment_id*/) {
    return true;
}

}  // namespace nport::face
