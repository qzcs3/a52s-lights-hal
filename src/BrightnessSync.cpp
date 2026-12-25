#include "BrightnessSync.h"

#include <android/binder_ibinder.h>
#include <android/binder_manager.h>
#include <android/binder_parcel.h>
#include <android/log.h>

#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>

#define LOG_TAG "A52sLightsHal"

namespace a52s::lights {
namespace {

constexpr const char* kDisplayServiceName = "display";
constexpr const char* kDisplayManagerDescriptor =
    "android.hardware.display.IDisplayManager";
// android.hardware.display.IDisplayManager$Stub.TRANSACTION_getBrightness
constexpr uint32_t kTransactionGetBrightness = 39;
constexpr int32_t kDisplayId = 0;
// Keep the poll interval at 40 ms even after the value settles. The drag
// trace showed that a brightness update arriving after the 1.2 s active
// window could wait almost the full 250 ms idle interval before the HAL
// noticed it. This bounds that post-update delay to roughly one sample.
// Trade-off: this performs about 25 DisplayManager binder queries per second
// while the panel is on, instead of about 4 per second at the old idle rate.
constexpr auto kFastPollInterval = std::chrono::milliseconds(40);
constexpr auto kIdlePollInterval = std::chrono::milliseconds(40);
constexpr auto kActiveWindow = std::chrono::milliseconds(1200);

}  // namespace

BrightnessSync::~BrightnessSync() {
    if (thread_.joinable()) thread_.join();
}

void BrightnessSync::start() {
    if (started_) return;
    started_ = true;
    thread_ = std::thread(&BrightnessSync::loop, this);
}

bool BrightnessSync::queryRawBrightnessDiag(float* out, int* stage,
                                            int32_t* transactStatus,
                                            int32_t* exception) {
    *stage = 0;
    *transactStatus = STATUS_OK;
    *exception = -999;
    AIBinder* binder = AServiceManager_getService(kDisplayServiceName);
    if (binder == nullptr) {
        *stage = 1;
        return false;
    }
    // AIBinder_prepareTransaction requires the binder to be associated
    // with a class and writes the interface-token header itself from the
    // class descriptor. Define a client-only class carrying the Java
    // IDisplayManager descriptor so the header matches what the Java
    // stub enforces.
    static AIBinder_Class* displayClass = AIBinder_Class_define(
        kDisplayManagerDescriptor,
        [](void* /*args*/) -> void* { return nullptr; },
        [](void* /*userData*/) {},
        [](AIBinder* /*binder*/, transaction_code_t /*code*/, const AParcel* /*in*/,
           AParcel* /*out*/) -> binder_status_t {
            return STATUS_UNKNOWN_TRANSACTION;
        });
    if (displayClass == nullptr || !AIBinder_associateClass(binder, displayClass)) {
        *stage = 2;
        AIBinder_decStrong(binder);
        return false;
    }

    AParcel* data = nullptr;
    AParcel* reply = nullptr;
    bool ok = false;
    if (AIBinder_prepareTransaction(binder, &data) == STATUS_OK) {
        AParcel_writeInt32(data, kDisplayId);
        binder_status_t ts =
            AIBinder_transact(binder, kTransactionGetBrightness, &data, &reply, 0);
        *transactStatus = static_cast<int32_t>(ts);
        if (ts == STATUS_OK && reply != nullptr) {
            int32_t exc = -1;
            float value = 0.0f;
            if (AParcel_readInt32(reply, &exc) != STATUS_OK) {
                *stage = 5;
            } else if (exc != 0) {
                *exception = exc;
                *stage = 4;
            } else if (AParcel_readFloat(reply, &value) != STATUS_OK) {
                *stage = 5;
            } else {
                *out = value;
                *exception = exc;
                ok = true;
            }
        } else {
            *stage = 3;
        }
    } else {
        *stage = 2;
    }
    if (data != nullptr) AParcel_delete(data);
    if (reply != nullptr) AParcel_delete(reply);
    AIBinder_decStrong(binder);
    return ok;
}

bool BrightnessSync::queryRawBrightness(float* out) {
    int stage = 0;
    int32_t ts = STATUS_OK;
    int32_t exc = 0;
    return queryRawBrightnessDiag(out, &stage, &ts, &exc);
}

void BrightnessSync::loop() {
    int lastNode = -1;
    float lastRaw = -1.0f;
    bool failing = false;
    auto lastChange = std::chrono::steady_clock::now() - kActiveWindow;
    while (true) {
        float raw = 0.0f;
        int stage = 0;
        int32_t ts = STATUS_OK;
        int32_t exc = 0;
        bool ok = queryRawBrightnessDiag(&raw, &stage, &ts, &exc) &&
                  std::isfinite(raw) && raw > 0.0f;
        if (ok) {
            if (failing) {
                failing = false;
                __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
                                    "sync: getBrightness recovered raw=%.1f", raw);
            }
            auto now = std::chrono::steady_clock::now();
            if (std::fabs(raw - lastRaw) >= 0.5f) {
                lastRaw = raw;
                lastChange = now;
            }
            int node = panel_->mapRawToNode(raw);
            if (node >= 0 && node != lastNode) {
                if (panel_->writeNodeIfPanelOn(node)) {
                    __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
                                        "sync: raw=%.1f node=%d/%d", raw, node,
                                        panel_->maxNode());
                    lastNode = node;
                } else {
                    // Panel off (dpms Off) or transient I/O error: retry on
                    // the next poll and force a rewrite when the panel is on.
                    lastNode = -1;
                }
            }
        } else {
            if (!failing) {
                failing = true;
                __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                                    "sync: getBrightness failed stage=%d transact=%d "
                                    "exception=%d raw=%f",
                                    stage, ts, exc, raw);
            }
            // Force a rewrite on recovery (e.g. after reboot/screen-on edges).
            lastNode = -1;
        }
        auto now = std::chrono::steady_clock::now();
        bool moving = failing || panel_->isPanelOn() == false ||
                      (now - lastChange) < kActiveWindow || lastNode < 0;
        std::this_thread::sleep_for(moving ? kFastPollInterval
                                           : kIdlePollInterval);
    }
}

}  // namespace a52s::lights
