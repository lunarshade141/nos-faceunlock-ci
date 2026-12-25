#include "CameraCapture.h"
#include <camera/NdkCameraDevice.h>
#include <camera/NdkCameraManager.h>
#include <camera/NdkCaptureRequest.h>
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>

namespace nport::face {
namespace {

struct CaptureCtx {
    std::mutex mu;
    std::condition_variable cv;
    bool got_frame = false;
    bool device_error = false;
    CapturedFrame frame;
};

static inline uint8_t clampU8(int v) {
    return static_cast<uint8_t>(std::max(0, std::min(255, v)));
}

static void onDeviceDisconnected(void* ctx, ACameraDevice*) {
    auto* c = static_cast<CaptureCtx*>(ctx);
    std::lock_guard<std::mutex> lk(c->mu);
    c->device_error = true;
    c->cv.notify_all();
}

static void onDeviceError(void* ctx, ACameraDevice*, int) {
    auto* c = static_cast<CaptureCtx*>(ctx);
    std::lock_guard<std::mutex> lk(c->mu);
    c->device_error = true;
    c->cv.notify_all();
}

static void onSessionActive(void*, ACameraCaptureSession*) {}
static void onSessionReady(void*, ACameraCaptureSession*) {}
static void onSessionClosed(void*, ACameraCaptureSession*) {}

static void onImageAvailable(void* ctx, AImageReader* reader) {
    auto* c = static_cast<CaptureCtx*>(ctx);
    AImage* img = nullptr;
    if (AImageReader_acquireLatestImage(reader, &img) != AMEDIA_OK || !img) return;

    int32_t w = 0, h = 0;
    AImage_getWidth(img, &w);
    AImage_getHeight(img, &h);

    uint8_t *yData = nullptr, *uData = nullptr, *vData = nullptr;
    int yLen = 0, uLen = 0, vLen = 0;
    int yStride = 0, uStride = 0, vStride = 0;
    int uPix = 1, vPix = 1;

    AImage_getPlaneData(img, 0, &yData, &yLen);
    AImage_getPlaneData(img, 1, &uData, &uLen);
    AImage_getPlaneData(img, 2, &vData, &vLen);
    AImage_getPlaneRowStride(img, 0, &yStride);
    AImage_getPlaneRowStride(img, 1, &uStride);
    AImage_getPlaneRowStride(img, 2, &vStride);
    AImage_getPlanePixelStride(img, 1, &uPix);
    AImage_getPlanePixelStride(img, 2, &vPix);

    if (yData && uData && vData && w > 0 && h > 0) {
        std::vector<uint8_t> rgb(static_cast<size_t>(w) * static_cast<size_t>(h) * 3);
        for (int row = 0; row < h; ++row) {
            for (int col = 0; col < w; ++col) {
                int y = static_cast<int>(yData[row * yStride + col]);
                int uvRow = row >> 1;
                int uvCol = col >> 1;
                int u = static_cast<int>(uData[uvRow * uStride + uvCol * uPix]) - 128;
                int v = static_cast<int>(vData[uvRow * vStride + uvCol * vPix]) - 128;
                int r = y + ((359 * v) >> 8);
                int g = y - ((88 * u + 183 * v) >> 8);
                int b = y + ((454 * u) >> 8);
                size_t idx = (static_cast<size_t>(row) * static_cast<size_t>(w) + static_cast<size_t>(col)) * 3;
                rgb[idx + 0] = clampU8(r);
                rgb[idx + 1] = clampU8(g);
                rgb[idx + 2] = clampU8(b);
            }
        }
        std::lock_guard<std::mutex> lk(c->mu);
        if (!c->got_frame) {
            c->frame.ok = true;
            c->frame.width = w;
            c->frame.height = h;
            c->frame.rgb = std::move(rgb);
            c->got_frame = true;
            c->cv.notify_all();
        }
    }
    AImage_delete(img);
}

static std::string findFrontCameraId(ACameraManager* mgr) {
    ACameraIdList* list = nullptr;
    if (ACameraManager_getCameraIdList(mgr, &list) != ACAMERA_OK || !list) return {};
    std::string result;
    for (int i = 0; i < list->numCameras; ++i) {
        ACameraMetadata* meta = nullptr;
        if (ACameraManager_getCameraCharacteristics(mgr, list->cameraIds[i], &meta) != ACAMERA_OK || !meta) {
            continue;
        }
        ACameraMetadata_const_entry entry{};
        if (ACameraMetadata_getConstEntry(meta, ACAMERA_LENS_FACING, &entry) == ACAMERA_OK &&
            entry.count > 0 && entry.data.u8[0] == ACAMERA_LENS_FACING_FRONT) {
            result = list->cameraIds[i];
            ACameraMetadata_free(meta);
            break;
        }
        ACameraMetadata_free(meta);
    }
    ACameraManager_deleteCameraIdList(list);
    return result;
}

}  // namespace

CapturedFrame CameraCapture::captureFrontFrame(int32_t width,
                                               int32_t height,
                                               int32_t timeout_ms,
                                               const std::atomic<bool>* canceled) {
    CapturedFrame err;
    if (canceled && canceled->load()) {
        err.error = "canceled";
        return err;
    }

    ACameraManager* mgr = ACameraManager_create();
    if (!mgr) {
        err.error = "ACameraManager_create failed";
        return err;
    }

    std::string camId = findFrontCameraId(mgr);
    if (camId.empty()) {
        ACameraManager_delete(mgr);
        err.error = "no front camera found";
        return err;
    }

    CaptureCtx ctx;
    AImageReader* reader = nullptr;
    ANativeWindow* window = nullptr;
    ACameraDevice* device = nullptr;
    ACaptureSessionOutputContainer* outputs = nullptr;
    ACaptureSessionOutput* output = nullptr;
    ACameraOutputTarget* target = nullptr;
    ACaptureRequest* request = nullptr;
    ACameraCaptureSession* session = nullptr;

    auto cleanup = [&]() {
        if (session) {
            ACameraCaptureSession_stopRepeating(session);
            ACameraCaptureSession_close(session);
            session = nullptr;
        }
        if (request) { ACaptureRequest_free(request); request = nullptr; }
        if (target) { ACameraOutputTarget_free(target); target = nullptr; }
        if (output) { ACaptureSessionOutput_free(output); output = nullptr; }
        if (outputs) { ACaptureSessionOutputContainer_free(outputs); outputs = nullptr; }
        if (device) { ACameraDevice_close(device); device = nullptr; }
        if (reader) { AImageReader_delete(reader); reader = nullptr; }
        ACameraManager_delete(mgr);
    };

    if (AImageReader_new(width, height, AIMAGE_FORMAT_YUV_420_888, 2, &reader) != AMEDIA_OK || !reader) {
        cleanup();
        err.error = "AImageReader_new failed";
        return err;
    }
    AImageReader_ImageListener imgListener{&ctx, onImageAvailable};
    AImageReader_setImageListener(reader, &imgListener);
    AImageReader_getWindow(reader, &window);

    ACameraDevice_StateCallbacks devCb{&ctx, onDeviceDisconnected, onDeviceError};
    if (ACameraManager_openCamera(mgr, camId.c_str(), &devCb, &device) != ACAMERA_OK || !device) {
        cleanup();
        err.error = "ACameraManager_openCamera failed";
        return err;
    }

    ACaptureSessionOutputContainer_create(&outputs);
    ACaptureSessionOutput_create(window, &output);
    ACaptureSessionOutputContainer_add(outputs, output);

    ACameraOutputTarget_create(window, &target);
    ACameraDevice_createCaptureRequest(device, TEMPLATE_PREVIEW, &request);
    ACaptureRequest_addTarget(request, target);

    ACameraCaptureSession_stateCallbacks sesCb{&ctx, onSessionClosed, onSessionReady, onSessionActive};
    if (ACameraDevice_createCaptureSession(device, outputs, &sesCb, &session) != ACAMERA_OK || !session) {
        cleanup();
        err.error = "createCaptureSession failed";
        return err;
    }

    ACameraCaptureSession_setRepeatingRequest(session, nullptr, 1, &request, nullptr);

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    {
        std::unique_lock<std::mutex> lk(ctx.mu);
        while (!ctx.got_frame && !ctx.device_error) {
            if (canceled && canceled->load()) break;
            if (ctx.cv.wait_until(lk, deadline) == std::cv_status::timeout) break;
        }
    }

    // Immediately release camera before returning (zero hold, zero Aperture contention)
    cleanup();

    if (ctx.got_frame) return std::move(ctx.frame);
    if (canceled && canceled->load()) {
        err.error = "canceled";
    } else if (ctx.device_error) {
        err.error = "camera device error";
    } else {
        err.error = "camera capture timeout";
    }
    return err;
}

}  // namespace nport::face
