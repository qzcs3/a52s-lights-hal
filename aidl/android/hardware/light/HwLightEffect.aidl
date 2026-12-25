package android.hardware.light;

/**
 * A multi-frame light effect (Android 17 ILights V3 wire format).
 * Field order/types verified against the framework parcelable in
 * services.jar (android.hardware.light.HwLightEffect).
 */
@VintfStability
parcelable HwLightEffect {
    int lightId;
    int[] frames;
    int[] colors;
    int iterations;
    boolean preemptive;
    int framePeriodMillis;
    byte interpolationType;
}
