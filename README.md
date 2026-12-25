# a52s-lights-hal — clean-room `android.hardware.light.ILights` V3 for Samsung Galaxy A52s 5G

ColorOS 17.0.1 (Android 17) port for `a52sxq` (SM7325).

The ColorOS framework's `LightsService` binds
`android.hardware.light.ILights/default` expecting AIDL **V3**
(`setLightState=1`, `getLights=2`, `setLightEffects=3`; interface hash
`8fa9fb09512f2d9c7a42ba5408006e0440dfdc72`). The stock Samsung service on the
A52s is an incompatible V1 `ILights`/`ISehLights` implementation, and the
ColorOS display stack forces brightness through
`SurfaceControl -> SurfaceFlinger -> HWC`, which on this port drops the
value on the Samsung SDM/SVM path. The result is a brightness slider that
does nothing.

This repository contains a clean-room, LL-NDK-only replacement that keeps
the existing service filename, init service name, SELinux domain and VINTF
instance so no framework JAR patching is needed:

```
/vendor/bin/hw/vendor.samsung.hardware.light-service
service vendor.samsung.hardware.light-default (label: hal_light_default)
instance android.hardware.light.ILights/default (VINTF version 3)
```

## How brightness works

1. **Raw value source.** A background thread calls
   `IDisplayManager.getBrightness(0)` on the `display` service every 40 ms
   while the value is moving (QS drag, brightness ramp animation,
   auto-brightness changes). The current idle interval is also 40 ms, so
   brightness changes remain bounded to roughly one sample interval. The reply is
   the same raw ColorOS brightness (`222..8191`, mode 1 multi-brightness)
   that the slider controls.
2. **Gamma 2.2 curve.** The raw value is mapped onto the panel backlight
   node (`max_brightness=486`, AMOLED drive levels):

   ```
   node = clamp(round((raw / 8192)^2.2 * max_brightness), 1, max_brightness)
   ```

   The exponent matches the A52s' stock perceptual response (the same
   math validated earlier in the deodexed framework fix, now implemented
   in the HAL instead of patching `services.jar`). Raw `> 0` clamps to at
   least 1 so the lowest slider step stays dim instead of blanking the
   panel.

   Example anchors (max node 486): `222 -> 1`, `1000 -> 5`, `2053 -> 23`,
   `3000 -> 53`, `4675 -> 141`, `6000 -> 245`, `8191 -> 486`.
3. **Panel node write.** Writes
   `/sys/class/backlight/panel0-backlight/brightness`, guarded by
   `/sys/class/drm/card0-DSI-1/dpms == "On"` (the Samsung SDE driver
   rejects writes while the panel is off). The HAL retries on the next
   poll and forces a rewrite after screen-on edges and recovery from
   binder errors.
4. **`ILights` calls.** `getLights()` reports a single backlight light
   (`id=0`, `ordinal=0`, `type=BACKLIGHT=0`). `setLightState()` handles
   the legacy ARGB alpha byte path (`alpha` mapped linearly to the node;
   `color == 0` turns off; alpha 0 is ignored because ColorOS passes
   float-as-color values whose alpha byte can be 0). `setLightEffects()`
   is accepted and ignored (no LED effects on this backlight).

## SELinux / VINTF / init changes staged with the binary

- `vendor/etc/vintf/manifest/lights-default-sec.xml`: add `<version>3</version>`.
- `vendor/etc/init/lights-default-sec.rc`: add
  `interface aidl android.hardware.light.ILights/default`.
- `vendor/etc/selinux/vendor_sepolicy.cil`:
  - `(allow hal_light_default system_server_30_0 (binder (call transfer)))`
  - `(allow hal_light_default display_service_30_0 (service_manager (find)))`

  `hal_light_default` already has access to `vendor_sysfs_graphics`
  (`panel0-backlight/brightness`) and `sysfs` (`card0-DSI-1/dpms`). Policy
  compiles with on-device `secilc -c 31` with no new neverallow violations.

## Build

Requires Android NDK 27 and SDK build-tools 34 `aidl`:

```sh
./standalone/build.sh
```

Outputs the stripped ARM64 PIE binary at
`standalone/dist/vendor/bin/hw/vendor.samsung.hardware.light-service`.
`./standalone/verify.sh` checks the ELF, LL-NDK-only dependencies
(`libbinder_ndk`, `liblog`, `libdl`, `libm`, `libc`) and required
symbols/strings.

Self-tests (run on device as root):

```sh
vendor.samsung.hardware.light-service --local-probe        # mapping + alpha path
vendor.samsung.hardware.light-service --sync-probe         # 5 binder getBrightness samples
vendor.samsung.hardware.light-service --trace-probe 15000  # 15 s, 40 ms samples for QS drag
```

## Live verification (vendor v81, 2026-12-25)

- Service running under `u:r:hal_light_default:s0`, Enforcing, zero new
  AVCs; `dumpsys lights` shows `Light id=0 ordinal=0`.
- `settings put system screen_brightness` sweep in both directions tracks
  the node exactly (`222→1 … 8191→486`) with measured latency ~65–100 ms.
- QS slider drag changes brightness end-to-end across the continuous
  range without top-end saturation, **but only commits after the finger
  is lifted** (see Known issue below).
- Screen-off (`dpms Off`) writes are skipped; on wake/resume the next poll
  rewrites the correct value.

## QS live-drag brightness (HAL-only reference adaptation)

- **Reference behavior:** the ColorOS smali guide's `OplusDisplayPowerControllerExtImpl.notifyBrightnessChange(F)` clamps the logical brightness to `0..8192`, maps it to the A52s backlight using the Gamma 2.2 curve, and writes `/sys/class/backlight/panel0-backlight/brightness` immediately. This direct-write behavior has now been translated into the existing HAL's `ILights.setLightState()` path; no system app or framework JAR is modified.
- **HAL change:** when ColorOS sends `state.color` with alpha byte clear and integer payload `0..8192`, `LightsService::setLightState()` now treats that payload as raw logical brightness, uses `PanelBrightness::mapRawToNode()` (same Gamma 2.2 mapping), and writes the node immediately if `dpms == On`. Alpha-zero values outside `0..8192` remain ignored. `BrightnessSync` remains as fallback for persistent brightness and auto-brightness changes; its idle poll is also 40 ms, limiting post-update polling wait to roughly one sample.
- **Prior trace:** the user's [trace](file:///home/spize/projects/rom-porting/a52s/ColorOS/ColorOS-17.0.1/analyzing/logcat-p2/logs/a52s-lights-hal-trace.log) sampled `IDisplayManager.getBrightness(0)` and the panel node, not HAL `setLightState()` calls. It showed five DisplayManager transitions and panel convergence delays of 40–245 ms. That trace did not establish whether `setLightState()` receives intermediate brightness values during the drag; the direct HAL path is the exact behavior this adaptation is intended to cover.
- **Verification state:** standalone ARM64 build, source-tree verifier, and staged-binary verifier pass. The built binary is staged at `target/vendor/bin/hw/vendor.samsung.hardware.light-service`; existing `vendor_file_contexts` and `vendor_fs_config` entries already define `hal_light_default_exec` and UID 0/GID 2000/mode 0755. It has not been flashed or device-tested. Next verify logcat lines `setLightState: raw brightness=...` during a held drag and compare the physical panel node. If those calls do not occur until release, the source event is not reaching `ILights` during drag, and this HAL-only route cannot make it live.
- **Diagnostic probe:** `--trace-probe [duration_ms]` samples the DisplayManager value and panel node every 40 ms; it does not write sysfs.

## Temporary ColorOS screen-brightness boost

- ColorOS 17's `PowerManagerService` tracks the temporary display boost for five seconds. `BoostBrightnessStrategy` uses the model's maximum brightness, but `IDisplayManager.getBrightness(0)` returns the user's setting rather than that effective boosted value.
- `BrightnessSync` now queries `android.os.IPowerManager.isScreenBrightnessBoosted()` (transaction 63, reverse-engineered from the donor `framework.jar`). While true, it writes the A52s backlight maximum (`max_brightness`, observed as 486) only when DPMS is `On`. On expiry, it restores the mapped current setting; if the PowerManager query fails, it also falls back to the normal setting rather than pinning maximum brightness.
- SELinux adds only service-manager `find` for `power_service_30_0` to `hal_light_default`; its existing Binder call permission to `system_server_30_0` is reused. The existing vendor config entries for `vendor_sepolicy.cil` already specify root:root 0644 and `vendor_configs_file`.
- Logs include `screen brightness boost active/inactive`, `sync: raw=... boost=... node=...`, and a one-shot warning if the boost query cannot be made. This path is source- and build-verified only until tested on the Galaxy A52s.

## Notes / history

- `include/BrightnessTable.h` and `tools/gen_brightness_table.py` are the
  earlier donor-nits-table mapping (Ace 6 `display_brightness_config_P_7`
  XML). It saturated at raw 4675 and is no longer used by the HAL; kept as
  reference only.
- `aidl/` holds the V3 parcelables/interface reconstructed from the
  framework `services.jar` stubs; `standalone/build.sh` regenerates the
  NDK bindings from them.
