#!/usr/bin/env bash
# Standalone host build of the clean-room A52s lights HAL
# (android.hardware.light.ILights V3) using Android NDK 27 + SDK aidl.
#
# Never modifies target/ or flashes the device.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
ROM_TREE="${ROM_TREE:-$ROOT/../../../target}"
BUILD="$ROOT/standalone/build"
DIST="$ROOT/standalone/dist"
API="${API:-30}"
VERSION="3"

find_ndk() {
    local candidates=()
    [ -n "${NDK:-}" ] && candidates+=("$NDK")
    [ -n "${ANDROID_NDK_ROOT:-}" ] && candidates+=("$ANDROID_NDK_ROOT")
    [ -n "${ANDROID_NDK_HOME:-}" ] && candidates+=("$ANDROID_NDK_HOME")
    candidates+=(
        /home/spize/dev/Android/Sdk/ndk/27.0.12077973
        /home/spize/dev/Android/Sdk/ndk/28.2.13676358
        /opt/android-sdk/ndk/27.3.13750724
    )
    for c in "${candidates[@]}"; do
        [ -d "$c" ] || continue
        if [ -x "$c/toolchains/llvm/prebuilt/linux-x86_64/bin/clang++" ]; then
            echo "$c/toolchains/llvm/prebuilt/linux-x86_64"
            return 0
        fi
        if [ -x "$c/bin/clang++" ]; then
            echo "$c"
            return 0
        fi
    done
    return 1
}

find_aidl() {
    local candidates=()
    [ -n "${AIDL:-}" ] && candidates+=("$AIDL")
    candidates+=(
        /home/spize/dev/Android/Sdk/build-tools/34.0.0/aidl
        /home/spize/dev/Android/Sdk/build-tools/35.0.0/aidl
        /opt/android-sdk/build-tools/34.0.0/aidl
    )
    for c in "${candidates[@]}"; do
        [ -x "$c" ] && { echo "$c"; return 0; }
    done
    return 1
}

find_libbinder_ndk() {
    local candidates=()
    [ -n "${LIBBINDER_NDK:-}" ] && candidates+=("$LIBBINDER_NDK")
    [ -n "${BINDER_LIB:-}" ] && candidates+=("$BINDER_LIB")
    candidates+=(
        "$ROM_TREE/system/system/lib64/libbinder_ndk.so"
        "$ROM_TREE/vendor/lib64/libbinder_ndk.so"
    )
    for c in "${candidates[@]}"; do
        if [ -f "$c" ]; then
            # Capture nm output first: `nm | grep -q` can make nm exit on
            # SIGPIPE under `set -o pipefail` and falsely report no match.
            local symbols
            symbols="$("$TOOLCHAIN/bin/llvm-nm" -D --defined-only "$c" 2>/dev/null || true)"
            if printf '%s\n' "$symbols" | grep -q 'AServiceManager_addService'; then
                echo "$c"
                return 0
            fi
        fi
    done
    return 1
}

TOOLCHAIN="$(find_ndk)" || { echo "ERROR: no NDK found (set NDK=/path/to/ndk)"; exit 1; }
AIDL_BIN="$(find_aidl)" || { echo "ERROR: no SDK aidl found (set AIDL=/path/to/aidl)"; exit 1; }
BINDER_LIB="$(find_libbinder_ndk)" || {
    echo "ERROR: no usable LL-NDK libbinder_ndk.so found (set LIBBINDER_NDK)"; exit 1; }
CXX="$TOOLCHAIN/bin/aarch64-linux-android${API}-clang++"
LLVM_STRIP="$TOOLCHAIN/bin/llvm-strip"
[ -x "$CXX" ] || { echo "ERROR: $CXX is missing"; exit 1; }
SYSROOT="$TOOLCHAIN/sysroot"

# Regenerate the A52s raw->node brightness curve (deterministic from the
# ColorOS intended-nits table and checked-in A52s mRawNits calibration).
python3 "$ROOT/tools/gen_raw_brightness_curve.py" \
    "$ROM_TREE/system/system_ext/etc/display_brightness_config_default.xml" \
    "$ROOT/data/a52s_panel_mRawNits.txt" \
    "$ROOT/include/RawBrightnessCurve.h"

echo "toolchain : $TOOLCHAIN"
echo "aidl      : $AIDL_BIN"
echo "binder lib: $BINDER_LIB"
echo "api       : $API"
echo "interface : ILights V${VERSION}"

rm -rf "$BUILD"
mkdir -p "$BUILD/obj" "$DIST/vendor/bin/hw" "$DIST/vendor/etc/init" "$DIST/vendor/etc/vintf/manifest"

echo "== generating AIDL V${VERSION} stubs =="
GEN="$BUILD/aidl_gen"
mkdir -p "$GEN"
"$AIDL_BIN" \
    --lang=ndk \
    --structured \
    --stability=vintf \
    --version="$VERSION" \
    -I "$ROOT/aidl" \
    --header_out="$GEN" \
    -o "$GEN" \
    "$ROOT/aidl/android/hardware/light/HwLight.aidl" \
    "$ROOT/aidl/android/hardware/light/HwLightState.aidl" \
    "$ROOT/aidl/android/hardware/light/HwLightEffect.aidl" \
    "$ROOT/aidl/android/hardware/light/ILights.aidl"

echo "== compiling =="
COMMON_FLAGS=(
    --target=aarch64-linux-android${API}
    -std=c++20
    -fno-exceptions
    -fno-rtti
    -fPIC
    -fvisibility=hidden
    -ffunction-sections
    -fdata-sections
    -DBINDER_STABILITY_SUPPORT
    -O2
    -I"$ROOT/include"
    -I"$ROOT/src"
    -I"$ROOT/src/compat_include"
    -I"$GEN"
    --sysroot="$SYSROOT"
)
STRICT_FLAGS=(-Wall -Wextra -Werror -Wno-unused-parameter -Wno-deprecated-declarations)

OWN_SOURCES=(
    "$ROOT/src/PanelBrightness.cpp"
    "$ROOT/src/LightsService.cpp"
    "$ROOT/src/BrightnessSync.cpp"
    "$ROOT/src/main.cpp"
)
GEN_SOURCES=()
while IFS= read -r gen; do
    GEN_SOURCES+=("$gen")
done < <(find "$GEN/android" -name '*.cpp' | sort)

OBJECTS=()
for src in "${OWN_SOURCES[@]}"; do
    obj="$BUILD/obj/$(echo "${src#$ROOT/}" | tr '/' '_').o"
    "$CXX" "${COMMON_FLAGS[@]}" "${STRICT_FLAGS[@]}" -c "$src" -o "$obj"
    OBJECTS+=("$obj")
done
for src in "${GEN_SOURCES[@]}"; do
    obj="$BUILD/obj/$(echo "${src#$ROOT/}" | tr '/' '_').o"
    "$CXX" "${COMMON_FLAGS[@]}" -Wno-deprecated-declarations -c "$src" -o "$obj"
    OBJECTS+=("$obj")
done

echo "== linking =="
SYSROOT_LIB="$SYSROOT/usr/lib/aarch64-linux-android"
[ -f "$SYSROOT_LIB/libc++_static.a" ] || { echo "ERROR: libc++_static.a missing"; exit 1; }

OUT="$DIST/vendor/bin/hw/vendor.samsung.hardware.light-service"
BINDER_DIR="$(dirname "$BINDER_LIB")"
"$CXX" \
    --target=aarch64-linux-android${API} \
    -fno-exceptions \
    -fno-rtti \
    -fPIC -pie \
    --sysroot="$SYSROOT" \
    -Wl,-z,relro,-z,now \
    -Wl,--gc-sections \
    -Wl,--as-needed \
    -Wl,--no-undefined \
    "${OBJECTS[@]}" \
    "$SYSROOT_LIB/libc++_static.a" \
    "$SYSROOT_LIB/libc++abi.a" \
    -L"$BINDER_DIR" -Wl,--no-as-needed -lbinder_ndk -llog -Wl,--as-needed -ldl \
    -o "$OUT"

"$LLVM_STRIP" --strip-unneeded "$OUT"

cat > "$DIST/vendor/etc/init/lights-default-sec.rc" <<'EOF'
service vendor.samsung.hardware.light-default /vendor/bin/hw/vendor.samsung.hardware.light-service
    class hal
    user system
    group system
    interface aidl android.hardware.light.ILights/default
EOF

cat > "$DIST/vendor/etc/vintf/manifest/lights-default-sec.xml" <<'EOF'
<manifest version="1.0" type="device">
    <hal format="aidl">
        <name>android.hardware.light</name>
        <version>3</version>
        <fqname>ILights/default</fqname>
    </hal>
</manifest>
EOF

echo "== built =="
ls -lh "$OUT"

"$HERE/verify.sh" "$OUT"
