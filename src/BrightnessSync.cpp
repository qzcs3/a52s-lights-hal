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
constexpr const char* kPowerServiceName = "power";
constexpr const char* kDisplayManagerDescriptor =
    "android.hardware.display.IDisplayManager";
constexpr const char* kPowerManagerDescriptor = "android.os.IPowerManager";
// android.hardware.display.IDisplayManager$Stub.TRANSACTION_getBrightness
constexpr uint32_t kTransactionGetBrightness = 39;
// android.os.IPowerManager$Stub.TRANSACTION_isScreenBrightnessBoosted
constexpr uint32_t kTransactionIsScreenBrightnessBoosted = 63;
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
        data = nullptr;  // AIBinder_transact takes ownership of the input parcel.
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

bool BrightnessSync::queryScreenBrightnessBoosted(bool* out) {
    int stage = 0;
    int32_t ts = STATUS_OK;
    int32_t exc = 0;
    return queryScreenBrightnessBoostedDiag(out, &stage, &ts, &exc);
}

bool BrightnessSync::queryScreenBrightnessBoostedDiag(
    bool* out, int* stage, int32_t* transactStatus, int32_t* exception) {
    *stage = 0;
    *transactStatus = STATUS_OK;
    *exception = -999;
    AIBinder* binder = AServiceManager_getService(kPowerServiceName);
    if (binder == nullptr) {
        *stage = 1;
        return false;
    }

    static AIBinder_Class* powerClass = AIBinder_Class_define(
        kPowerManagerDescriptor,
        [](void* /*args*/) -> void* { return nullptr; },
        [](void* /*userData*/) {},
        [](AIBinder* /*binder*/, transaction_code_t /*code*/, const AParcel* /*in*/,
           AParcel* /*out*/) -> binder_status_t {
            return STATUS_UNKNOWN_TRANSACTION;
        });
    if (powerClass == nullptr || !AIBinder_associateClass(binder, powerClass)) {
        *stage = 2;
        AIBinder_decStrong(binder);
        return false;
    }

    AParcel* data = nullptr;
    AParcel* reply = nullptr;
    bool ok = false;
    if (AIBinder_prepareTransaction(binder, &data) == STATUS_OK) {
        binder_status_t ts = AIBinder_transact(
            binder, kTransactionIsScreenBrightnessBoosted, &data, &reply, 0);
        data = nullptr;  // AIBinder_transact takes ownership of the input parcel.
        *transactStatus = static_cast<int32_t>(ts);
        if (ts == STATUS_OK && reply != nullptr) {
            int32_t exc = -1;
            bool value = false;
            if (AParcel_readInt32(reply, &exc) != STATUS_OK) {
                *stage = 5;
            } else if (exc != 0) {
                *exception = exc;
                *stage = 4;
            } else if (AParcel_readBool(reply, &value) != STATUS_OK) {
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

void BrightnessSync::loop() {
    int lastNode = -1;
    float lastRaw = -1.0f;
    bool brightnessFailing = false;
    bool boostQueryFailing = false;
    bool lastBoostState = false;
    bool boostStateKnown = false;
    auto lastChange = std::chrono::steady_clock::now() - kActiveWindow;
    while (true) {
        float raw = 0.0f;
        int rawStage = 0;
        int32_t rawStatus = STATUS_OK;
        int32_t rawException = 0;
        bool rawOk = queryRawBrightnessDiag(
                         &raw, &rawStage, &rawStatus, &rawException) &&
                     std::isfinite(raw) && raw > 0.0f;

        bool boosted = false;
        int boostStage = 0;
        int32_t boostStatus = STATUS_OK;
        int32_t boostException = 0;
        bool boostOk = queryScreenBrightnessBoostedDiag(
            &boosted, &boostStage, &boostStatus, &boostException);
        if (boostOk) {
            if (boostQueryFailing) {
                boostQueryFailing = false;
                __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
                                    "sync: isScreenBrightnessBoosted recovered state=%d",
                                    boosted ? 1 : 0);
            }
            if (!boostStateKnown || boosted != lastBoostState) {
                __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
                                    "sync: screen brightness boost %s",
                                    boosted ? "active" : "inactive");
                lastBoostState = boosted;
                boostStateKnown = true;
            }
        } else {
            boosted = false;
            if (!boostQueryFailing) {
                boostQueryFailing = true;
                __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                                    "sync: isScreenBrightnessBoosted failed "
                                    "stage=%d transact=%d exception=%d; using normal brightness",
                                    boostStage, boostStatus, boostException);
            }
        }

        if (rawOk) {
            if (brightnessFailing) {
                brightnessFailing = false;
                __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
                                    "sync: getBrightness recovered raw=%.1f", raw);
            }
            auto now = std::chrono::steady_clock::now();
            if (std::fabs(raw - lastRaw) >= 0.5f) {
                lastRaw = raw;
                lastChange = now;
            }
        } else {
            if (!brightnessFailing) {
                brightnessFailing = true;
                __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                                    "sync: getBrightness failed stage=%d transact=%d "
                                    "exception=%d raw=%f",
                                    rawStage, rawStatus, rawException, raw);
            }
        }

        // A boost request bypasses the user brightness setting in the
        // framework. DMS.getBrightness() only reports that setting, so use
        // PowerManagerService's boost flag to select the real panel maximum.
        // When the boost expires (or the query fails), resume the setting
        // value rather than leaving the panel pinned at maximum.
        int node = boosted ? panel_->maxNode()
                           : ((rawOk ? raw : lastRaw) > 0.0f
                                  ? panel_->mapRawToNode(rawOk ? raw : lastRaw)
                                  : -1);
        if (node >= 0 && node != lastNode) {
            if (panel_->writeNodeIfPanelOn(node)) {
                __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
                                    "sync: raw=%.1f boost=%d node=%d/%d",
                                    raw, boosted ? 1 : 0, node, panel_->maxNode());
                lastNode = node;
            } else {
                // Panel off (dpms Off) or transient I/O error: retry on
                // the next poll and force a rewrite when the panel is on.
                lastNode = -1;
            }
        }
        auto now = std::chrono::steady_clock::now();
        bool moving = brightnessFailing || boostQueryFailing ||
                      !panel_->isPanelOn() || (now - lastChange) < kActiveWindow ||
                      lastNode < 0;
        std::this_thread::sleep_for(moving ? kFastPollInterval
                                           : kIdlePollInterval);
    }
}

}  // namespace a52s::lights
