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
   auto-brightness changes) and backs off to 250 ms when idle. The reply is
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
vendor.samsung.hardware.light-service --local-probe   # mapping + alpha path
vendor.samsung.hardware.light-service --sync-probe    # binder getBrightness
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

## Known issue (not yet addressed in code)

- **QS slider does not update live while dragging (2026-12-25, user
  report):** moving the brightness slider in Quick Settings only changes
  the panel after the finger is released — unlike stock behavior where
  brightness follows the drag continuously. The HAL itself tracks raw
  brightness changes in ~65–100 ms when `IDisplayManager.getBrightness(0)`
  changes, so this is not the HAL polling/poll-rate path; it appears to be
  ColorOS slider/framework commit behavior (brightness value not pushed
  to `DisplayManager` until touch-up). Deferred by request — noted for a
  future fix (do not patch framework JARs; investigate slider/provider
  side first).

## Notes / history

- `include/BrightnessTable.h` and `tools/gen_brightness_table.py` are the
  earlier donor-nits-table mapping (Ace 6 `display_brightness_config_P_7`
  XML). It saturated at raw 4675 and is no longer used by the HAL; kept as
  reference only.
- `aidl/` holds the V3 parcelables/interface reconstructed from the
  framework `services.jar` stubs; `standalone/build.sh` regenerates the
  NDK bindings from them.
