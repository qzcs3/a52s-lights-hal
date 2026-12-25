package android.hardware.light;

/**
 * State for a hardware light (Android 17 ILights V3 wire format).
 * Field order/types verified against the framework parcelable in
 * services.jar (android.hardware.light.HwLightState):
 * int color, byte flashMode, int flashOnMs, int flashOffMs, byte brightnessMode.
 */
@VintfStability
parcelable HwLightState {
    /** ARGB color; for the backlight, alpha carries the brightness. */
    int color;
    /** Flash mode byte (NONE=0, TIMED=1, HARDWARE=2). */
    byte flashMode;
    int flashOnMs;
    int flashOffMs;
    /** Brightness mode byte (USER=0, SENSOR=1, LOW_PERSISTENCE=2). */
    byte brightnessMode;
}
