#pragma once

#include <mutex>
#include <string>

namespace a52s::lights {

// Owns the A52s panel backlight node
// (/sys/class/backlight/panel0-backlight/brightness, max 486) and converts
// ColorOS raw brightness values (222..8191) to node values with a Gamma 2.2
// perceptual curve: node = round((raw / 8192)^2.2 * maxNode).
class PanelBrightness {
public:
    // Reads max_brightness; returns false if the node is unreadable.
    bool init();
    int maxNode() const { return maxNode_; }

    // Map a raw ColorOS brightness (as returned by
    // IDisplayManager.getBrightness) to a panel node value.
    // Returns -1 for invalid input.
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
