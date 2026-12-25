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

1. **Live value source.** A background thread polls
   `IDisplayManager.getBrightnessInfo(0)` (transaction 43) on the `display`
   service every 40 ms, both while moving and idle. The reply contains both
   the committed setting (`brightness`) and the live effective target
   (`adjustedBrightness`). The HAL prefers a finite positive
   `adjustedBrightness`, falls back to `brightness`, then legacy
   `IDisplayManager.getBrightness(0)` (transaction 39), then the last cached
   raw value on binder errors. During a held QS drag ColorOS updates only
   `adjustedBrightness`; `brightness`/`getBrightness(0)` stays at the old
   setting until the finger is lifted, which was the original release-only
   behavior.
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
   binder errors. While `dpms` is `Off` the framework reports an off-state
   `adjustedBrightness` (observed 222), but the HAL does not write it; on
   wake the next poll writes the real target brightness.
4. **Temporary screen brightness boost.** ColorOS `PowerManagerService`
   holds a five-second display boost via `BoostBrightnessStrategy`. The HAL
   queries `IPowerManager.isScreenBrightnessBoosted()` (transaction 63) on
   the `power` service. While true (and the panel is `On`) it writes the
   panel maximum; after expiry it restores the mapped current effective
   brightness. If the boost query fails, the HAL falls back to the normal
   mapping rather than pinning maximum.
5. **`ILights` calls.** `getLights()` reports a single backlight light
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
  - `(allow hal_light_default power_service_30_0 (service_manager (find)))`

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
`./standalone/verify.sh <binary>` checks the ELF, LL-NDK-only dependencies
(`libbinder_ndk`, `liblog`, `libdl`, `libm`, `libc`) and required
symbols/strings.

Self-tests (run on device as root):

```sh
vendor.samsung.hardware.light-service --local-probe        # mapping + alpha path
vendor.samsung.hardware.light-service --sync-probe         # 5 getBrightnessInfo(0) samples
vendor.samsung.hardware.light-service --trace-probe 15000  # 15 s, 40 ms samples + panel node
```

## Live verification (vendor v83, 2026-12-25)

- Binary SHA-256
  `d3a0d929a257f38ff140c09e0b41051170fdfbeae6120676f48c6ce392e3da65`
  (307,584 bytes); `verify.sh` reports `VERIFY ALL_CHECKS_PASSED`; staged at
  `target/vendor/bin/hw/vendor.samsung.hardware.light-service` and flashed in
  `vendor.img` v83 (`94f8e4d6ae71447b1c6e3a62f9f2d6b1fa3422cda2bff30a668e32ddd3e44844`,
  965 MiB EROFS, MIO `mkfs.erofs 1.8.10`, UUID
  `4bb21885-c151-db8e-726c-44be5133c28c`, no `BIG_PCLUSTER`).
- `boot_completed=1`, SDK 37, Enforcing, light service running as
  `u:r:hal_light_default:s0` (PID 1090), `dumpsys lights` shows
  `Light id=0 ordinal=0`, zero new AVCs (only the pre-existing non-fatal
  `boot_status_prop` read denial).
- `settings put system screen_brightness` sweep in both directions tracks
  the node exactly (`222→1, 1000→5, 2053→23, 3000→53, 4675→141, 6000→245,
  8191→486` and reverse) with measured latency ~65–100 ms.
- QS held drag (down, 5 s swipe): node updated live
  `200→190→…→41` across 103 HAL writes with `source=adjusted`
  (`adjustedBrightness` 5436→2670) while the committed `brightness` field
  stayed at 5471 until release — no wait for finger lift.
- QS held drag (up, 5 s swipe): node updated live `1→2→…→20` across
  19 HAL writes (`adjustedBrightness` 617→1907) while `brightness` stayed
  at 222.
- Sleep/wake: writes skipped while `dpms Off`; wake restores the mapped
  brightness (e.g. `1934→node 20`, `5471→node 200`).
- Temporary brightness boost: root `service call power 59 i64 <uptime_ms>`
  produced `screen brightness boost active` and
  `source=adjusted raw=8191.0 brightness=3000.0 adjusted=8191.0 boost=1 node=486/486`;
  on expiry, `screen brightness boost inactive` and
  `source=adjusted raw=3000.0 brightness=3000.0 adjusted=3000.0 boost=0 node=53/486`.
- On-device `--sync-probe`: 5/5 `ok=1 stage=0 transact=0 exception=0
  brightness=5471.0 adjusted=5471.0 effective=5471.0 node=200`.
- Device left at `screen_brightness=5471`, `screen_off_timeout=60000`,
  `stay_on_while_plugged_in=0`, Enforcing.

## Notes / history

- `include/BrightnessTable.h` and `tools/gen_brightness_table.py` are the
  earlier donor-nits-table mapping (Ace 6 `display_brightness_config_P_7`
  XML). It saturated at raw 4675 and is no longer used by the HAL; kept as
  reference only.
- `aidl/` holds the V3 parcelables/interface reconstructed from the
  framework `services.jar` stubs; `standalone/build.sh` regenerates the
  NDK bindings from them.
