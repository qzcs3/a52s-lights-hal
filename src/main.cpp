#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/log.h>

#include <unistd.h>

#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "BrightnessSync.h"
#include "LightsService.h"

#define LOG_TAG "A52sLightsHal"

namespace {

using aidl::android::hardware::light::HwLight;
using aidl::android::hardware::light::HwLightState;

std::string readNodeValue() {
    FILE* f = fopen("/sys/class/backlight/panel0-backlight/brightness", "r");
    if (f == nullptr) return "";
    char buf[32] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    std::string v(buf, n);
    while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) {
        v.pop_back();
    }
    return v;
}

// Local self-test without binder registration:
// getLights shape, alpha->node mapping, raw->node mapping, node write.
int localProbe() {
    auto service = ndk::SharedRefBase::make<a52s::lights::LightsService>();
    a52s::lights::PanelBrightness& panel = service->panel();
    int failures = 0;
    auto check = [&](bool cond, const char* what) {
        printf("%s: %s\n", cond ? "PASS" : "FAIL", what);
        if (!cond) failures++;
    };

    check(panel.init(), "panel max_brightness readable");
    printf("max node = %d\n", panel.maxNode());

    std::vector<HwLight> lights;
    auto st = service->getLights(&lights);
    check(st.isOk(), "getLights ok");
    check(lights.size() == 1 && lights[0].id == 0 && lights[0].type == 0,
          "getLights returns single backlight id=0 type=0");

    // Monotone A52s LUT anchors from ColorOS intended nits + mRawNits.
    const int n0 = panel.mapRawToNode(0.0f);
    const int n1 = panel.mapRawToNode(1.0f);
    const int n222 = panel.mapRawToNode(222.0f);
    const int n1000 = panel.mapRawToNode(1000.0f);
    const int n5701 = panel.mapRawToNode(5701.0f);
    const int n6410 = panel.mapRawToNode(6410.0f);
    const int n8191 = panel.mapRawToNode(8191.0f);
    const int n8192 = panel.mapRawToNode(8192.0f);
    const int n10239 = panel.mapRawToNode(10239.0f);
    printf("raw 0->%d 1->%d 222->%d 1000->%d 5701->%d 6410->%d 8191->%d "
           "8192->%d 10239->%d (max %d)\n",
           n0, n1, n222, n1000, n5701, n6410, n8191, n8192, n10239,
           panel.maxNode());
    check(n0 == 0 && n1 == 1 && n222 == 2 && n1000 == 7 && n5701 == 155 &&
              n6410 == 190 && n8191 == 294 && n8192 == 294 &&
              n10239 == panel.maxNode(),
          "monotone A52s LUT anchors match");
    check(panel.mapRawToNode(-1.0f) == -1, "negative raw rejected");
    check(panel.mapRawToNode(20000.0f) == panel.maxNode(),
          "raw above curve range clamps to max node");
    check(panel.mapRawToNode(109.4f) == 1 && panel.mapRawToNode(109.6f) == 2,
          "fractional raw interpolates between LUT entries");
    bool curveOk = true;
    int prevNode = -1;
    for (int raw = 0; raw <= 10239; raw++) {
        const int node = panel.mapRawToNode(static_cast<float>(raw));
        if (raw == 0) {
            if (node != 0) curveOk = false;
        } else if (node < 1 || node < prevNode || node > panel.maxNode() ||
                   node - prevNode > 1) {
            curveOk = false;
        }
        prevNode = node;
    }
    check(curveOk, "raw 0..10239 monotonic with at most one node per step");

    // Alpha path: alpha=255 -> max.
    HwLightState state;
    state.color = static_cast<int32_t>(0xFF000000u);
    st = service->setLightState(0, state);
    check(st.isOk(), "setLightState alpha=255 ok");
    std::string v = readNodeValue();
    printf("node after alpha=255: %s\n", v.c_str());
    check(v == std::to_string(panel.maxNode()), "node == max after alpha=255");

    // Alpha path: alpha=0x80 -> ~half.
    state.color = static_cast<int32_t>(0x80000000u);
    st = service->setLightState(0, state);
    check(st.isOk(), "setLightState alpha=128 ok");
    v = readNodeValue();
    printf("node after alpha=128: %s\n", v.c_str());
    check(v == std::to_string(panel.mapAlphaToNode(128)),
          "node == alpha-mapped value");

    // Restore a mid value so the probe does not leave the panel dark/max.
    panel.writeNode(255);

    printf("local_probe: %s (%d failures)\n", failures == 0 ? "ALL_PASS" : "FAILURES",
           failures);
    return failures == 0 ? 0 : 1;
}

}  // namespace

int syncProbe() {
    a52s::lights::PanelBrightness panel;
    if (!panel.init()) {
        printf("FAIL: panel init\n");
        return 1;
    }
    a52s::lights::BrightnessSync sync(&panel);
    int failures = 0;
    for (int i = 0; i < 5; i++) {
        a52s::lights::DisplayBrightnessInfo info;
        int stage = 0;
        int32_t ts = 0;
        int32_t exc = 0;
        bool ok = sync.queryBrightnessInfoDiag(&info, &stage, &ts, &exc);
        float effective = 0.0f;
        if (ok) {
            if (std::isfinite(info.adjustedBrightness) &&
                info.adjustedBrightness > 0.0f) {
                effective = info.adjustedBrightness;
            } else if (std::isfinite(info.brightness) && info.brightness > 0.0f) {
                effective = info.brightness;
            }
        }
        printf("try %d: ok=%d stage=%d transact=%d exception=%d "
               "brightness=%f adjusted=%f effective=%f node=%d\n",
               i, ok ? 1 : 0, stage, ts, exc, info.brightness,
               info.adjustedBrightness, effective,
               panel.mapRawToNode(effective));
        if (!ok) failures++;
        usleep(200000);
    }
    printf("sync_probe: %s (%d failures)\n", failures == 0 ? "ALL_PASS" : "FAILURES",
           failures);
    return failures == 0 ? 0 : 1;
}

int traceProbe(int durationMs) {
    // This probe can run from /data/local/tmp under the shell domain, which
    // may not have sysfs permissions. Keep maxNode's known A52s default and
    // make the panel read best-effort; the probe never writes sysfs.
    a52s::lights::PanelBrightness panel;
    a52s::lights::BrightnessSync sync(&panel);
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    const auto deadline = start + std::chrono::milliseconds(durationMs);
    int failures = 0;
    int sample = 0;
    printf("trace_probe: duration_ms=%d interval_ms=40; drag the QS slider during capture\n",
           durationMs);
    while (Clock::now() < deadline) {
        a52s::lights::DisplayBrightnessInfo info;
        int stage = 0;
        int32_t ts = 0;
        int32_t exc = 0;
        const bool ok = sync.queryBrightnessInfoDiag(&info, &stage, &ts, &exc);
        float effective = 0.0f;
        if (ok) {
            if (std::isfinite(info.adjustedBrightness) &&
                info.adjustedBrightness > 0.0f) {
                effective = info.adjustedBrightness;
            } else if (std::isfinite(info.brightness) && info.brightness > 0.0f) {
                effective = info.brightness;
            }
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 Clock::now() - start)
                                 .count();
        printf("sample=%d t_ms=%lld ok=%d stage=%d transact=%d exception=%d "
               "brightness=%.1f adjusted=%.1f effective=%.1f node=%d panel=%s\n",
               sample++, static_cast<long long>(elapsed), ok ? 1 : 0, stage, ts,
               exc, info.brightness, info.adjustedBrightness, effective,
               panel.mapRawToNode(effective), readNodeValue().c_str());
        if (!ok) failures++;
        fflush(stdout);
        usleep(40000);
    }
    printf("trace_probe: finished samples=%d failures=%d\n", sample, failures);
    return failures == 0 ? 0 : 1;
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--local-probe") == 0) return localProbe();
        if (strcmp(argv[i], "--sync-probe") == 0) return syncProbe();
        if (strcmp(argv[i], "--trace-probe") == 0) {
            long durationMs = 10000;
            if (i + 1 < argc) {
                char* end = nullptr;
                const long parsed = std::strtol(argv[i + 1], &end, 10);
                if (end != argv[i + 1] && *end == '\0') {
                    durationMs = parsed;
                    i++;
                }
            }
            if (durationMs < 1000) durationMs = 1000;
            if (durationMs > 60000) durationMs = 60000;
            return traceProbe(static_cast<int>(durationMs));
        }
    }

    std::signal(SIGPIPE, SIG_IGN);
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    auto service = ndk::SharedRefBase::make<a52s::lights::LightsService>();
    if (!service->panel().init()) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG,
                            "panel node unreadable; continuing with default max");
    }

    auto binder = service->asBinder();
    if (binder.get() == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "Failed to create binder");
        return 1;
    }
    static constexpr const char kInstance[] = "android.hardware.light.ILights/default";
    binder_exception_t status = AServiceManager_addService(binder.get(), kInstance);
    if (status != EX_NONE) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG,
                            "AServiceManager_addService(%s) failed: %d", kInstance,
                            static_cast<int>(status));
        return 1;
    }
    __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "Registered %s (V3, A52s)", kInstance);

    static a52s::lights::BrightnessSync sync(&service->panel());
    sync.start();

    ABinderProcess_joinThreadPool();
    return 0;
}
