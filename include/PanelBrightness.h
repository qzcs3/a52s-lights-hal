#pragma once

#include <mutex>
#include <string>

namespace a52s::lights {

// Owns the A52s panel backlight node
// (/sys/class/backlight/panel0-backlight/brightness, 487 hardware nodes,
// max 486) and converts ColorOS raw brightness levels (0..10239) to panel
// nodes using a monotone LUT generated from the ColorOS intended-nits table
// and the A52s panel's measured mRawNits calibration (RawBrightnessCurve.h).
// Normal slider levels 222..8191 map to nodes 2..294 (~486 nits); the
// extended range 8192..10239 continues up to node 486 (800 nits).
class PanelBrightness {
public:
    // Reads max_brightness; returns false if the node is unreadable.
    bool init();
    int maxNode() const { return maxNode_; }

    // Map a raw ColorOS brightness (as returned by
    // IDisplayManager.getBrightnessInfo) to a panel node value.
    // Fractional raw values interpolate linearly between adjacent LUT
    // entries. Returns -1 for invalid input; raw <= 0 maps to 0; any
    // positive raw maps to at least 1; raw > 10239 clamps to the curve max.
    int mapRawToNode(float raw) const;
    // Map an ARGB alpha byte (0..255) to a panel node value.
    int mapAlphaToNode(int alpha) const;

    // Write the node unconditionally. Returns false on I/O error.
    bool writeNode(int value);
    // Write only when the DSI connector reports dpms == "On"
    // (writes while the panel is off fail in the Samsung SDE driver).
    bool writeNodeIfPanelOn(int value);
    bool isPanelOn();

private:
    bool readTextFile(const char* path, std::string* out);
    bool writeTextFile(const char* path, const std::string& data);

    int maxNode_ = 486;
    std::mutex mutex_;
};

}  // namespace a52s::lights
