#include "PanelBrightness.h"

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

// ColorOS raw brightness spans 0..8192 (222..8191 in practice). The panel
// node is linear in drive current, while human perception is roughly
// logarithmic, so a linear raw->node mapping makes low slider positions
// jump and high ones feel dead. Gamma 2.2 matches the stock A52s curve:
//   node = round((raw / 8192)^2.2 * maxNode)
// This is the same math previously validated in the deodexed framework
// (ace-turbo-6v brightness-fix.md), now implemented in the HAL instead
// of patching services.jar. Raw values > 0 clamp to at least 1 so the
// lowest slider step stays dim instead of blanking the backlight.
constexpr double kRawFullScale = 8192.0;
constexpr double kGamma = 2.2;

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
    int level = static_cast<int>(lround(raw));
    if (level <= 0) return 0;
    double normalized = static_cast<double>(level) / kRawFullScale;
    if (normalized > 1.0) normalized = 1.0;
    long node = lround(std::pow(normalized, kGamma) * maxNode_);
    int result = clampInt(static_cast<int>(node), 0, maxNode_);
    if (result < 1) result = 1;
    return result;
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
