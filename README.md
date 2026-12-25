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
2. **A52s-calibrated monotone brightness LUT.** ColorOS raw brightness spans
   `0..10239` (normal slider `222..8191`, extended range `8192..10239`). Its
   `display_brightness_config_default.xml` assigns each raw level an intended
   luminance in nits, while the stock A52s panel calibration
   (`DisplayDeviceConfig.mRawNits`) gives the measured luminance of the 487
   hardware backlight nodes (`0..486`; node 0 = 2.0 nits, node 1 = 2.31094,
   node 2 = 2.76562, node 293 = 485.48386, node 294 = 486.95016,
   node 486 = 800.0 nits).

   `tools/gen_raw_brightness_curve.py` generates
   `include/RawBrightnessCurve.h` (10,240 entries) from the ColorOS table and
   checked-in `data/a52s_panel_mRawNits.txt` (487 values from stock A52s
   `dumpsys display`). For each raw level > 0 it inverts the A52s `mRawNits`
   table at that level's ColorOS intended nits with linear interpolation,
   rounds half-up to the nearest node, clamps positive raw values to
   `[1, 486]`, maps raw 0 to node 0, then applies a running maximum over raw
   levels. The envelope removes small downward jitter in the ColorOS nits
   column and produces an explicit nondecreasing LUT with at most one node
   step per raw level. The normal maximum raw 8191 maps to node **294**
   (matching ColorOS `mNormalMaxNit = 487.2`, just above A52s node 294's
   486.95 nits); extended raw 10239 maps to node 486 (800 nits).

   At runtime `mapRawToNode()` linearly interpolates between adjacent LUT
   entries for fractional raw values (e.g. `109.4 -> 1`, `109.6 -> 2`), maps
   raw 0 to 0, clamps any positive value to at least node 1 and to
   `max_brightness` (486), clamps raw above 10239 to the curve maximum, and
   rejects negative/non-finite input.

   Anchors (max node 486): `0->0`, `1->1`, `222->2`, `1000->7`, `2048->25`,
   `3000->50`, `4096->87`, `5000->125`, `5701->155`, `6000->170`, `6410->190`,
   `7000->220`, `7500->247`, `8000->279`, `8191->294`, `8192->294`,
   `9000->370`, `10000->464`, `10239->486`.

   This replaces the earlier Gamma 2.2 formula, which did not match the A52s
   panel's measured response and produced visible brightness jumps on parts of
   the slider.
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

`build.sh` regenerates `include/RawBrightnessCurve.h` deterministically from
the ROM tree's `system/system_ext/etc/display_brightness_config_default.xml`
and `data/a52s_panel_mRawNits.txt` via
`tools/gen_raw_brightness_curve.py` before compiling (regeneration is
byte-identical to the committed header). It outputs the stripped ARM64 PIE
binary at
`standalone/dist/vendor/bin/hw/vendor.samsung.hardware.light-service`.
`./standalone/verify.sh <binary>` checks the ELF, LL-NDK-only dependencies
(`libbinder_ndk`, `liblog`, `libdl`, `libm`, `libc`) and required
symbols/strings.

Self-tests (run on device as root):

```sh
vendor.samsung.hardware.light-service --local-probe        # LUT anchors, full monotonic sweep + alpha path
vendor.samsung.hardware.light-service --sync-probe         # 5 getBrightnessInfo(0) samples
vendor.samsung.hardware.light-service --trace-probe 15000  # 15 s, 40 ms samples + panel node
```

## Live verification (vendor v84, 2026-12-25)

- **Binary/LUT:** binary SHA-256
  `53727c6632218fa4964e51c55c9f03d534ac2153f08d589b4387474647247afe`
  (328,680 bytes, stripped); `standalone/build.sh` and `verify.sh` reported
  `VERIFY ALL_CHECKS_PASSED`. `RawBrightnessCurve.h` regeneration is
  byte-identical (`cmp`), 10,240 entries, endpoints `0->0` / `10239->486`,
  max step 1. `data/a52s_panel_mRawNits.txt` has all 487 stock A52s
  `mRawNits` values and matches the extracted device table exactly.
- **On-device `--local-probe` (same binary hash, pre-flash):**
  `ALL_PASS (0 failures)` — `max node = 486`; single backlight light
  (`id=0, type=0`); anchors matched (`0->0 1->1 222->2 1000->7 5701->155
  6410->190 8191->294 8192->294 10239->486`); negative raw rejected; raw
  above curve range clamps to max; fractional raw interpolates
  (`109.4->1`, `109.6->2`); full `0..10239` sweep monotonic with at most one
  node per step; alpha 255 → 486 and alpha 128 → 243.
- **On-device `--trace-probe 3000`:** 73 samples, 0 failures
  (`brightness=2911.0 adjusted=2911.0 effective=2911.0 node=48 panel=48`).
- **Real QS held drag (`input swipe` on vertical brightness slider, 2.5 s
  each way):** up drag from committed `screen_brightness=5701` tracked live
  `source=adjusted` `5788→8191` and nodes `160→…→294` monotonically, with
  `brightness=5701` unchanged until release; down drag tracked
  `8107→2911` and nodes `288→…→48` monotonically (final setting applied at
  release). 40 ms polling; no dips/jumps.
- **Temporary boost / sleep:** `service call power 59 i64 <eventTime>` →
  `screen brightness boost active`, `boost=1 node=486/486`, then on expiry
  `boost inactive` and restored mapped node (`155/486` for raw 5701).
  While `dpms Off` no node writes occur; wake resynchronizes to the mapped
  value.
- **Flash:** staged at `target/vendor/bin/hw/vendor.samsung.hardware.light-service`
  and packed into `target/vendor.img.v84new` with MIO `mkfs.erofs 1.8.10`
  (`-zlz4hc -T 0 --mount-point=/vendor --fs-config-file=target/config/vendor_fs_config
  --file-contexts=target/config/vendor_file_contexts`): 1,010,900,992 bytes
  (965 MiB EROFS), `incompat: lz4_0padding` only (no `BIG_PCLUSTER`), UUID
  `43b1aec5-0e47-3323-31b9-b2b1d3f1d5f9`, SHA-256
  `774ea01ee7a3ef644e8642bdf6d930b97a802ac800ca466695663ec9f28223e2`.
  Flashed via fastbootd (`4/4` OKAY, 25.442 s); rollback image is
  `target/vendor.img.v83new` (`94f8e4d6ae71447b1c6e3a62f9f2d6b1fa3422cda2bff30a668e32ddd3e44844`).
- **Post-flash (`R5CR9221AAW`, v84, Enforcing):** `sys.boot_completed=1`,
  SDK 37, light service running under `u:r:hal_light_default:s0` (PID 1099),
  `/vendor` mounted read-only EROFS (`dm-1`), live binary SHA matches
  `53727c66…`, `dumpsys lights` reports `Light id=0 ordinal=0`, only the
  pre-existing non-fatal `boot_status_prop` read AVC, no new AVCs. Installed
  service sweep: `6410→190`, `8191→294`, `10239→294` (ColorOS clamps normal
  `adjustedBrightness` to 8191), `222→2`, `5701→155`.
- **Device restored:** `screen_brightness=5701`, `screen_off_timeout=60000`,
  `stay_on_while_plugged_in=0`, Enforcing.

## Notes / history

- The earlier Gamma 2.2 mapping (`node=round((raw/8192)^2.2*486)`) shipped
  through v83 (`bb6a3da`, binary `d3a0d929…`); it overrode the low-end
  response relative to the A52s panel calibration and made perceived
  brightness step unevenly. v84 replaces it with the measured-nits LUT above.
- `include/BrightnessTable.h` and `tools/gen_brightness_table.py` are the
  older donor-nits-table mapping (Ace 6 `display_brightness_config_P_7`
  XML). They saturated and are no longer used by the HAL; kept as reference
  only.
- `include/RawBrightnessCurve.h` is a generated source file, checked in for
  reproducible builds; `standalone/build.sh` regenerates it from the ColorOS
  XML and A52s `data/a52s_panel_mRawNits.txt`.
- `aidl/` holds the V3 parcelables/interface reconstructed from the
  framework `services.jar` stubs; `standalone/build.sh` regenerates the
  NDK bindings from them.
