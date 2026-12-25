#pragma once

#include <aidl/android/hardware/light/BnLights.h>
#include <aidl/android/hardware/light/HwLight.h>
#include <aidl/android/hardware/light/HwLightEffect.h>
#include <aidl/android/hardware/light/HwLightState.h>

#include <vector>

#include "PanelBrightness.h"

namespace a52s::lights {

// Clean-room android.hardware.light.ILights (V3 wire format) for the A52s.
// Exposes a single backlight light (id 0, type BACKLIGHT=0) backed by
// /sys/class/backlight/panel0-backlight/brightness.
class LightsService : public aidl::android::hardware::light::BnLights {
public:
    LightsService() = default;

    ndk::ScopedAStatus getLights(
            std::vector<aidl::android::hardware::light::HwLight>* lights) override;
    ndk::ScopedAStatus setLightState(
            int32_t id,
            const aidl::android::hardware::light::HwLightState& state) override;
    ndk::ScopedAStatus setLightEffects(
            const std::vector<aidl::android::hardware::light::HwLightEffect>& effects) override;

    PanelBrightness& panel() { return panel_; }

private:
    PanelBrightness panel_;
};

}  // namespace a52s::lights
