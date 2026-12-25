#pragma once
#include <android/binder_ibinder.h>
#include <dlfcn.h>

namespace nport::face {

// Resolves platform-only symbols present at runtime in /system/lib64/libbinder_ndk.so
// (verified via readelf -Ws: AServiceManager_addService, AIBinder_markVintfStability).
// Avoids NDK stub link failures while calling the real Android platform implementation.
inline binder_status_t platformAddService(AIBinder* binder, const char* instance) {
    using Fn = binder_status_t (*)(AIBinder*, const char*);
    static Fn fn = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "AServiceManager_addService"));
    if (!fn) {
        void* h = dlopen("libbinder_ndk.so", RTLD_NOW | RTLD_GLOBAL);
        if (h) fn = reinterpret_cast<Fn>(dlsym(h, "AServiceManager_addService"));
    }
    return fn ? fn(binder, instance) : STATUS_UNKNOWN_ERROR;
}

inline void platformMarkVintfStability(AIBinder* binder) {
    using Fn = void (*)(AIBinder*);
    static Fn fn = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "AIBinder_markVintfStability"));
    if (!fn) {
        void* h = dlopen("libbinder_ndk.so", RTLD_NOW | RTLD_GLOBAL);
        if (h) fn = reinterpret_cast<Fn>(dlsym(h, "AIBinder_markVintfStability"));
    }
    if (fn) fn(binder);
}

}  // namespace nport::face
