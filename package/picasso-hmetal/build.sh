#!/usr/bin/env bash
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
UP="$ROOT/build/research/ios-redfin/phone/hmetal/upstream"
MESA_REF="$ROOT/build/research/ios-redfin/phone/hmetal/mesa"
OUT="$ROOT/build/hmetal"
SDK="/home/tritm/theos/sdks/iPhoneOS16.5.sdk"

CLANG="${CLANG:-clang++-18}"
LLD="${LLD:-ld64.lld-18}"
AR="${AR:-llvm-ar-18}"

mkdir -p "$OUT/obj"
rm -f "$OUT"/obj/*.o "$OUT/libhakios-metal.a" "$OUT/hakios-metal-probe"

CXXFLAGS=(
    -target arm64-apple-ios16.0
    -isysroot "$SDK"
    -std=c++17
    -O2 -g
    -Wall -Wextra -Werror
    -Wno-unused-function
    -DHAKIOS_METAL_NATIVE_ADRENO
    -include "$HERE/picasso_clock_compat.h"
    -I"$UP/include"
    -I"$HERE"
    -I"$ROOT/drivers/NativeAdreno"
)

LIBS=()
if [ -n "${MESA:-}" ] && [ "${MESA}" != "0" ]; then
    if [ -z "${IOS_MESA_SRC:-}" ] || [ -z "${IOS_MESA_BUILD:-}" ]; then
        if [ -f "$OUT/mesa/hmesa.env" ]; then
            # shellcheck disable=SC1091
            . "$OUT/mesa/hmesa.env"
        fi
    fi
    : "${IOS_MESA_SRC:?MESA=1 requires IOS_MESA_SRC (run build-mesa-ios.sh)}"
    : "${IOS_MESA_BUILD:?MESA=1 requires IOS_MESA_BUILD (run build-mesa-ios.sh)}"
    S="$IOS_MESA_SRC"
    B="$IOS_MESA_BUILD"

    DEFS_RAW="$(grep -m1 -A4 '^build src/freedreno/ir3/libfreedreno_ir3.a.p/ir3.c.o:' "$B/build.ninja" | grep -m1 ' ARGS = ' | tr ' ' '\n' | grep '^-D' | grep -v "[\"'\\\\]" || true)"
    [ -n "$DEFS_RAW" ] || { echo "no -D set for ir3.c.o in $B/build.ninja"; exit 1; }
    while IFS= read -r d; do
        [ -n "$d" ] && CXXFLAGS+=("$d")
    done <<< "$DEFS_RAW"

    for d in "$S/src" "$S/include" "$S/src/freedreno" "$S/src/freedreno/common" "$S/src/compiler" "$S/src/compiler/nir" \
        "$S/src/compiler/air" "$S/src/gallium/include" "$B/src" "$B/src/compiler" "$B/src/compiler/nir" "$B/src/freedreno" \
        "$B/src/freedreno/common" "$B/src/freedreno/isa"; do
        CXXFLAGS+=(-isystem "$d")
    done

    for a in src/compiler/air/libair.a src/freedreno/ir3/libfreedreno_ir3.a src/freedreno/isa/libir3encode.a \
        src/freedreno/isa/libir3decode.a src/compiler/isaspec/libisaspec.a src/compiler/nir/libnir.a src/compiler/libcompiler.a \
        src/freedreno/fdl/libfreedreno_layout.a src/freedreno/common/libfreedreno_common.a src/util/libmesa_util.a \
        src/util/libmesa_util_sse41.a src/util/blake3/libblake3.a src/c11/impl/libmesa_util_c11.a; do
        [ -f "$B/$a" ] && LIBS+=("$B/$a")
    done

    CB="$(cat "$UP/src/compiler.cpp" "$UP"/include/hakios-metal/*.hpp "${LIBS[@]}" | sha256sum | cut -c1-24)"
    MV="$(cat "$S/VERSION" 2>/dev/null || echo "${MESA_VERSION:-25.0.7}")"
    MP="$(cd "$MESA_REF" && cat *.patch air/*.c air/*.h air/meson.build | sha256sum | cut -c1-12)"
    MID="$MV+$MP"
    echo "$MID" > "$OUT/MESA_ID.txt"
    CXXFLAGS+=(
        -DHAKIOS_METAL_MESA
        -DHAKIOS_METAL_CACHE_BUILD="\"$CB\""
        -DHAKIOS_METAL_MESA_ID="\"$MID\""
    )
    LIBS+=(-lz -lm)
fi

CORE=(pm4 gpu command compute texture render link compiler metallib c_api fake_gpu)
for f in "${CORE[@]}"; do
    "$CLANG" "${CXXFLAGS[@]}" -c "$UP/src/$f.cpp" -o "$OUT/obj/$f.o"
done

"$CLANG" "${CXXFLAGS[@]}" -c "$HERE/picasso_native_adreno_transport.cpp" -o "$OUT/obj/picasso_native_adreno_transport.o"

"$AR" --format=darwin rcs "$OUT/libhakios-metal.a" "$OUT"/obj/*.o

"$CLANG" "${CXXFLAGS[@]}" -Wno-missing-field-initializers -c "$UP/tools/probe.cpp" -o "$OUT/obj/probe.o"

"$LLD" -arch arm64 -platform_version ios 16.0 16.5 -syslibroot "$SDK" \
    "$OUT/obj/probe.o" "$OUT/libhakios-metal.a" "${LIBS[@]}" \
    -framework IOKit -framework CoreFoundation -framework IOSurface \
    -lc++ -lobjc -lSystem -adhoc_codesign \
    -o "$OUT/hakios-metal-probe"

file "$OUT/hakios-metal-probe"
ls -la "$OUT/libhakios-metal.a" "$OUT/hakios-metal-probe"
