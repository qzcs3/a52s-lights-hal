package android.hardware.light;

import android.hardware.light.HwLight;
import android.hardware.light.HwLightEffect;
import android.hardware.light.HwLightState;

/**
 * Lights HAL (Android 17, interface V3 as declared by the framework
 * android.hardware.light.ILights stub in services.jar).
 * Transaction order matches the framework stub exactly:
 * setLightState=1, getLights=2, setLightEffects=3.
 */
@VintfStability
interface ILights {
    void setLightState(int id, in HwLightState state);
    HwLight[] getLights();
    void setLightEffects(in HwLightEffect[] effects);
}
