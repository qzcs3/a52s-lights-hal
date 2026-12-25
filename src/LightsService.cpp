#include "LightsService.h"

#include <android/log.h>

#define LOG_TAG "A52sLightsHal"

namespace a52s::lights {
namespace {

constexpr int32_t kBacklightId = 0;
constexpr int8_t kLightTypeBacklight = 0;

}  // namespace

ndk::ScopedAStatus LightsService::getLights(
        std::vector<aidl::android::hardware::light::HwLight>* lights) {
    aidl::android::hardware::light::HwLight light;
    light.id = kBacklightId;
    light.ordinal = 0;
    light.type = kLightTypeBacklight;
    light.minUpdatePeriodMillis = 0;
    *lights = {light};
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus LightsService::setLightState(
        int32_t id,
        const aidl::android::hardware::light::HwLightState& state) {
    if (id != kBacklightId) {
        // A52s exposes no other lights; accept and ignore.
        return ndk::ScopedAStatus::ok();
    }
    uint32_t color = static_cast<uint32_t>(state.color);
    int alpha = static_cast<int>((color >> 24) & 0xFFu);
    if (color == 0) {
        // Turn off (only meaningful while the panel is on).
        panel_.writeNodeIfPanelOn(0);
        return ndk::ScopedAStatus::ok();
    }
    if (alpha == 0) {
        // ColorOS' OplusDisplayPowerControllerExtImpl path forwards the
        // logical brightness as an integer in the color field (0..8192,
        // alpha byte clear). Treat only this bounded encoding as raw
        // brightness and write it immediately, matching the direct-write
        // behavior of notifyBrightnessChange(F) without patching framework.
        if (color <= 8192u) {
            const int raw = static_cast<int>(color);
            const int node = panel_.mapRawToNode(static_cast<float>(raw));
            __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG,
                                "setLightState: raw brightness=%d node=%d",
                                raw, node);
            panel_.writeNodeIfPanelOn(node);
            return ndk::ScopedAStatus::ok();
        }
        __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG,
                            "setLightState: alpha-zero color out of brightness range=0x%08x ignored",
                            color);
        return ndk::ScopedAStatus::ok();
    }
    int node = panel_.mapAlphaToNode(alpha);
    __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG,
                        "setLightState: id=%d color=0x%08x alpha=%d node=%d",
                        id, color, alpha, node);
    panel_.writeNodeIfPanelOn(node);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus LightsService::setLightEffects(
        const std::vector<aidl::android::hardware::light::HwLightEffect>& /*effects*/) {
    // The single A52s light has no effect engine (minUpdatePeriodMillis=0);
    // effects are accepted as a no-op for framework compatibility.
    return ndk::ScopedAStatus::ok();
}

}  // namespace a52s::lights
