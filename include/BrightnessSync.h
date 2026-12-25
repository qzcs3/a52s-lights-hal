#pragma once

#include <thread>

#include "PanelBrightness.h"

namespace a52s::lights {

// Polls IDisplayManager.getBrightness(displayId=0) and mirrors the raw
// ColorOS brightness onto the panel node.
//
// Why this exists: the ColorOS display stack forces brightness through
// SurfaceControl -> SurfaceFlinger -> HWC, where the Samsung SDM path
// forwards to a missing SVM daemon and the value is dropped (SF reports
// displayBrightness=nullopt). The lights HAL is therefore the only
// reliable writer of the panel node on the A52s. getBrightness returns
// the raw ColorOS value (222..8191) including ramp animation and
// auto-brightness results, so polling it keeps manual QS drags,
// Settings slider changes, and auto-brightness all effective.
class BrightnessSync {
public:
    explicit BrightnessSync(PanelBrightness* panel) : panel_(panel) {}
    ~BrightnessSync();

    // Starts the polling thread (idempotent).
    void start();

    // One getBrightness call. Returns true and sets *out on success.
    bool queryRawBrightness(float* out);
    // Diagnostic variant for --sync-probe: stage 1=binder null,
    // 2=prepare failed, 3=transact failed, 4=bad exception header,
    // 5=read float failed, 0=ok.
    bool queryRawBrightnessDiag(float* out, int* stage, int32_t* transactStatus,
                                int32_t* exception);
    // Query ColorOS 17 PowerManagerService's temporary brightness-boost state.
    bool queryScreenBrightnessBoosted(bool* out);
    bool queryScreenBrightnessBoostedDiag(bool* out, int* stage,
                                          int32_t* transactStatus,
                                          int32_t* exception);

private:
    void loop();

    PanelBrightness* panel_;
    std::thread thread_;
    bool started_ = false;
};

}  // namespace a52s::lights
