#pragma once

#include <thread>

#include "PanelBrightness.h"

namespace a52s::lights {

// Effective ColorOS brightness returned by
// IDisplayManager.getBrightnessInfo(displayId=0).
//   brightness         - committed user setting (same value as getBrightness)
//   adjustedBrightness - live effective target, including QS drag temporary
//                        brightness and auto-brightness/ramp targets
struct DisplayBrightnessInfo {
    float brightness = 0.0f;
    float adjustedBrightness = 0.0f;
};

// Polls IDisplayManager.getBrightnessInfo(displayId=0) and mirrors the
// effective adjusted brightness onto the panel node.
//
// Why this exists: the ColorOS display stack forces brightness through
// SurfaceControl -> SurfaceFlinger -> HWC, where the Samsung SDM path
// forwards to a missing SVM daemon and the value is dropped (SF reports
// displayBrightness=nullopt). The lights HAL is therefore the only
// reliable writer of the panel node on the A52s.
//
// Why getBrightnessInfo rather than getBrightness: during a held QS slider
// drag the framework reports the user setting only at release, while
// getBrightnessInfo().adjustedBrightness changes continuously with the
// temporary brightness. Polling adjustedBrightness keeps the panel live
// during the drag and still tracks Settings changes and auto-brightness.
class BrightnessSync {
public:
    explicit BrightnessSync(PanelBrightness* panel) : panel_(panel) {}
    ~BrightnessSync();

    // Starts the polling thread (idempotent).
    void start();

    // One getBrightnessInfo(0) call. Returns true and fills *out on success.
    bool queryBrightnessInfo(DisplayBrightnessInfo* out);
    // Diagnostic variant for --sync-probe/--trace-probe: stage 1=binder null,
    // 2=class/prepare failed, 3=transact failed, 4=bad exception header,
    // 5=parcel read failed, 6=null BrightnessInfo, 0=ok.
    bool queryBrightnessInfoDiag(DisplayBrightnessInfo* out, int* stage,
                                 int32_t* transactStatus, int32_t* exception);

    // Legacy IDisplayManager.getBrightness(0) fallback. Returns the committed
    // user setting (not the live drag target). Kept in case getBrightnessInfo
    // is unavailable.
    bool queryRawBrightness(float* out);
    // Diagnostic variant (same stage codes as queryBrightnessInfoDiag): 1=binder
    // null, 2=class/prepare failed, 3=transact failed, 4=bad exception header,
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
