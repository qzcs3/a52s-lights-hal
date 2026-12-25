#!/usr/bin/env bash
# Verify the built lights HAL binary: LL-NDK only, expected imports/strings.
set -euo pipefail

BIN="${1:?usage: verify.sh <binary>}"
TC="${TC:-/home/spize/dev/Android/Sdk/ndk/27.0.12077973/toolchains/llvm/prebuilt/linux-x86_64/bin}"
READELF="$TC/llvm-readelf"
NM="$TC/llvm-nm"

fail() { echo "VERIFY FAIL: $1"; exit 1; }

[ -f "$BIN" ] || fail "binary missing: $BIN"

NEEDED="$($READELF -d "$BIN" | awk '/NEEDED/ {gsub(/[\[\]]/,"",$NF); print $NF}')"
echo "NEEDED: $(echo $NEEDED)"
for lib in $NEEDED; do
    case "$lib" in
        libbinder_ndk.so|liblog.so|libdl.so|libc.so|libm.so) ;;
        *) fail "unexpected dependency: $lib" ;;
    esac
done
echo $NEEDED | grep -qw libbinder_ndk.so || fail "libbinder_ndk.so not linked"

IMPORTS="$($NM -D -u "$BIN" 2>/dev/null | awk '{print $NF}' | sed 's/@.*//')"
for sym in AServiceManager_addService AIBinder_markVintfStability; do
    echo "$IMPORTS" | grep -qx "$sym" || fail "missing import: $sym"
done

STRINGS="$(strings "$BIN")"
echo "$STRINGS" | grep -q 'android.hardware.light.ILights/default' || fail "service name missing"
echo "$STRINGS" | grep -q '/sys/class/backlight/panel0-backlight/brightness' || fail "panel node path missing"
echo "$STRINGS" | grep -q 'android.hardware.display.IDisplayManager' || fail "display-manager descriptor missing"
echo "$STRINGS" | grep -q 'android.os.IPowerManager' || fail "power-manager descriptor missing"
grep -F -- '--trace-probe' <<< "$STRINGS" >/dev/null || fail "drag trace probe missing"
grep -F 'setLightState: raw brightness=' <<< "$STRINGS" >/dev/null || fail "raw brightness light-state path missing"

echo "VERIFY ALL_CHECKS_PASSED"
