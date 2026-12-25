#include "PanelBrightness.h"

#include "RawBrightnessCurve.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace a52s::lights {
namespace {

constexpr const char* kBrightnessPath =
    "/sys/class/backlight/panel0-backlight/brightness";
constexpr const char* kMaxBrightnessPath =
    "/sys/class/backlight/panel0-backlight/max_brightness";
constexpr const char* kDpmsPath = "/sys/class/drm/card0-DSI-1/dpms";

// ColorOS raw brightness spans 0..10239: the normal slider range is
// 222..8191 and 8192..10239 is the extended range. The ColorOS display
// brightness table assigns each raw level an intended luminance in nits,
// while the A52s panel calibration (mRawNits, 487 hardware nodes) says
// which node produces that luminance. RawBrightnessCurve.h is generated
// from those two tables by tools/gen_raw_brightness_curve.py, inverting
// mRawNits with linear interpolation and applying a running maximum so the
// small non-monotonic jitter in the ColorOS nits column cannot make the
// emitted node step down. Any positive raw maps to at least node 1 so the
// lowest slider step stays dim instead of blanking the backlight.

int clampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

}  // namespace

bool PanelBrightness::readTextFile(const char* path, std::string* out) {
    FILE* f = fopen(path, "r");
    if (f == nullptr) return false;
    char buf[128];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    if (n == 0) return false;
    buf[n] = '\0';
    out->assign(buf);
    return true;
}

bool PanelBrightness::writeTextFile(const char* path, const std::string& data) {
    int fd = open(path, O_WRONLY | O_TRUNC);
    if (fd < 0 && errno == EINVAL) fd = open(path, O_WRONLY);
    if (fd < 0) return false;
    ssize_t written = write(fd, data.data(), data.size());
    int savedErrno = errno;
    close(fd);
    errno = savedErrno;
    return written == static_cast<ssize_t>(data.size());
}

bool PanelBrightness::init() {
    std::string text;
    if (!readTextFile(kMaxBrightnessPath, &text)) return false;
    int v = atoi(text.c_str());
    if (v > 0) maxNode_ = v;
    return true;
}

int PanelBrightness::mapRawToNode(float raw) const {
    if (!std::isfinite(raw) || raw < 0.0f) return -1;
    if (raw <= 0.0f) return 0;
    const double position = static_cast<double>(raw);
    int node = 0;
    if (position >= static_cast<double>(kBrightnessCurveMaxRaw)) {
        node = kBrightnessCurveRawToNode[kBrightnessCurveMaxRaw];
    } else {
        const int lower = static_cast<int>(position);
        const double fraction = position - static_cast<double>(lower);
        const int lowerNode = kBrightnessCurveRawToNode[lower];
        const int upperNode = kBrightnessCurveRawToNode[lower + 1];
        node = static_cast<int>(std::lround(
            static_cast<double>(lowerNode) +
            fraction * static_cast<double>(upperNode - lowerNode)));
    }
    if (node < 1) node = 1;
    if (node > kBrightnessCurveMaxNode) node = kBrightnessCurveMaxNode;
    if (node > maxNode_) node = maxNode_;
    return node;
}

int PanelBrightness::mapAlphaToNode(int alpha) const {
    alpha = clampInt(alpha, 0, 255);
    return clampInt((alpha * maxNode_) / 255, 0, maxNode_);
}

bool PanelBrightness::writeNode(int value) {
    std::lock_guard<std::mutex> lock(mutex_);
    value = clampInt(value, 0, maxNode_);
    char buf[16];
    int len = snprintf(buf, sizeof(buf), "%d", value);
    return writeTextFile(kBrightnessPath, std::string(buf, len));
}

bool PanelBrightness::isPanelOn() {
    std::string text;
    if (!readTextFile(kDpmsPath, &text)) return false;
    // Connector dpms reads "On" / "Off".
    return text.rfind("On", 0) == 0;
}

bool PanelBrightness::writeNodeIfPanelOn(int value) {
    if (!isPanelOn()) return false;
    return writeNode(value);
}

}  // namespace a52s::lights
