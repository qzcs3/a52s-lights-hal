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
// android.hardware.display.IDisplayManager$Stub.TRANSACTION_getBrightnessInfo
constexpr uint32_t kTransactionGetBrightnessInfo = 43;
// android.os.IPowerManager$Stub.TRANSACTION_isScreenBrightnessBoosted
constexpr uint32_t kTransactionIsScreenBrightnessBoosted = 63;
constexpr int32_t kDisplayId = 0;

// AIBinder_prepareTransaction requires the binder to be associated with a
// class and writes the interface-token header itself from the class
// descriptor. Define one client-only class carrying the Java IDisplayManager
// descriptor, shared by getBrightness and getBrightnessInfo because a binder
// object is associated with a single class.
AIBinder_Class* displayManagerClass() {
    static AIBinder_Class* klass = AIBinder_Class_define(
        kDisplayManagerDescriptor,
        [](void* /*args*/) -> void* { return nullptr; },
        [](void* /*userData*/) {},
        [](AIBinder* /*binder*/, transaction_code_t /*code*/, const AParcel* /*in*/,
           AParcel* /*out*/) -> binder_status_t {
            return STATUS_UNKNOWN_TRANSACTION;
        });
    return klass;
}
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

bool BrightnessSync::queryBrightnessInfoDiag(DisplayBrightnessInfo* out,
                                             int* stage,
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
    AIBinder_Class* displayClass = displayManagerClass();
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
        binder_status_t ts = AIBinder_transact(
            binder, kTransactionGetBrightnessInfo, &data, &reply, 0);
        data = nullptr;  // AIBinder_transact takes ownership of the input parcel.
        *transactStatus = static_cast<int32_t>(ts);
        if (ts == STATUS_OK && reply != nullptr) {
            int32_t exc = -1;
            int32_t nonNull = 0;
            float brightness = 0.0f;
            float adjusted = 0.0f;
            // Reply layout: exception int, nullable marker int, then the
            // BrightnessInfo parcel fields (brightness, adjustedBrightness,
            // brightnessMinimum, ...). Only the two live-relevant floats are
            // read; the remaining fields are left in the reply parcel.
            if (AParcel_readInt32(reply, &exc) != STATUS_OK) {
                *stage = 5;
            } else if (exc != 0) {
                *exception = exc;
                *stage = 4;
            } else if (AParcel_readInt32(reply, &nonNull) != STATUS_OK) {
                *stage = 5;
            } else if (nonNull == 0) {
                *exception = exc;
                *stage = 6;
            } else if (AParcel_readFloat(reply, &brightness) != STATUS_OK) {
                *stage = 5;
            } else if (AParcel_readFloat(reply, &adjusted) != STATUS_OK) {
                *stage = 5;
            } else {
                out->brightness = brightness;
                out->adjustedBrightness = adjusted;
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

bool BrightnessSync::queryBrightnessInfo(DisplayBrightnessInfo* out) {
    int stage = 0;
    int32_t ts = STATUS_OK;
    int32_t exc = 0;
    return queryBrightnessInfoDiag(out, &stage, &ts, &exc);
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
    AIBinder_Class* displayClass = displayManagerClass();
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
    bool infoFailing = false;
    bool rawFailing = false;
    bool boostQueryFailing = false;
    bool lastBoostState = false;
    bool boostStateKnown = false;
    auto lastChange = std::chrono::steady_clock::now() - kActiveWindow;
    while (true) {
        // getBrightnessInfo returns both the committed user setting
        // (brightness) and the live effective target (adjustedBrightness).
        // During a held QS drag the latter animates continuously while
        // brightness stays at the old setting until release.
        DisplayBrightnessInfo info;
        int infoStage = 0;
        int32_t infoStatus = STATUS_OK;
        int32_t infoException = 0;
        const bool infoOk = queryBrightnessInfoDiag(
            &info, &infoStage, &infoStatus, &infoException);

        const char* rawSource = "none";
        float raw = 0.0f;
        bool rawOk = false;
        if (infoOk) {
            if (std::isfinite(info.adjustedBrightness) &&
                info.adjustedBrightness > 0.0f) {
                raw = info.adjustedBrightness;
                rawSource = "adjusted";
                rawOk = true;
            } else if (std::isfinite(info.brightness) && info.brightness > 0.0f) {
                raw = info.brightness;
                rawSource = "brightness";
                rawOk = true;
            }
        }
        if (infoOk && infoFailing) {
            infoFailing = false;
            __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
                                "sync: getBrightnessInfo recovered brightness=%.1f adjusted=%.1f",
                                info.brightness, info.adjustedBrightness);
        } else if (!infoOk && !infoFailing) {
            infoFailing = true;
            __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                                "sync: getBrightnessInfo failed stage=%d transact=%d "
                                "exception=%d; using getBrightness fallback",
                                infoStage, infoStatus, infoException);
        }

        // Legacy fallback for the committed setting when getBrightnessInfo
        // fails or reports no usable value.
        if (!rawOk) {
            float legacyRaw = 0.0f;
            int rawStage = 0;
            int32_t rawStatus = STATUS_OK;
            int32_t rawException = 0;
            const bool legacyOk =
                queryRawBrightnessDiag(&legacyRaw, &rawStage, &rawStatus,
                                       &rawException) &&
                std::isfinite(legacyRaw) && legacyRaw > 0.0f;
            if (legacyOk) {
                raw = legacyRaw;
                rawSource = "getBrightness";
                rawOk = true;
            } else if (!rawFailing) {
                rawFailing = true;
                __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                                    "sync: brightness query failed "
                                    "getBrightness stage=%d transact=%d exception=%d "
                                    "infoOk=%d brightness=%f adjusted=%f",
                                    rawStage, rawStatus, rawException,
                                    infoOk ? 1 : 0, info.brightness,
                                    info.adjustedBrightness);
            }
        }
        if (rawOk && rawFailing) {
            rawFailing = false;
            __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
                                "sync: brightness query recovered source=%s raw=%.1f",
                                rawSource, raw);
        }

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
            auto now = std::chrono::steady_clock::now();
            if (std::fabs(raw - lastRaw) >= 0.5f) {
                lastRaw = raw;
                lastChange = now;
            }
        }

        // A boost request bypasses the user brightness setting in the
        // framework. When it expires (or the query fails), resume the
        // effective adjusted brightness rather than leaving the panel pinned
        // at maximum.
        int node = -1;
        if (boosted) {
            node = panel_->maxNode();
        } else if (rawOk) {
            node = panel_->mapRawToNode(raw);
        } else if (lastRaw > 0.0f) {
            node = panel_->mapRawToNode(lastRaw);
        }
        if (node >= 0 && node != lastNode) {
            if (panel_->writeNodeIfPanelOn(node)) {
                __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
                                    "sync: source=%s raw=%.1f brightness=%.1f "
                                    "adjusted=%.1f boost=%d node=%d/%d",
                                    rawSource, raw, info.brightness,
                                    info.adjustedBrightness, boosted ? 1 : 0, node,
                                    panel_->maxNode());
                lastNode = node;
            } else {
                // Panel off (dpms Off) or transient I/O error: retry on
                // the next poll and force a rewrite when the panel is on.
                lastNode = -1;
            }
        }
        auto now = std::chrono::steady_clock::now();
        bool moving = infoFailing || rawFailing || boostQueryFailing ||
                      !panel_->isPanelOn() || (now - lastChange) < kActiveWindow ||
                      lastNode < 0;
        std::this_thread::sleep_for(moving ? kFastPollInterval
                                           : kIdlePollInterval);
    }
}

}  // namespace a52s::lights
