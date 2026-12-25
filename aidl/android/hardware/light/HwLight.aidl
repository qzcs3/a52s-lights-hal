package android.hardware.light;

/**
 * A single hardware light (Android 17 ILights V3 wire format).
 * Field order/types verified against the framework parcelable in
 * services.jar (android.hardware.light.HwLight): int, int, byte, int.
 */
@VintfStability
parcelable HwLight {
    int id;
    int ordinal;
    /**
     * Light type as a byte enum (BACKLIGHT=0, KEYBOARD=1, BUTTONS=2,
     * BATTERY=3, NOTIFICATIONS=4, ATTENTION=5, BLUETOOTH=6, WIFI=7,
     * MICROPHONE=8, CAMERA=9). Only BACKLIGHT is exposed on A52s.
     */
    byte type;
    int minUpdatePeriodMillis;
}
