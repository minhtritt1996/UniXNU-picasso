#!/usr/bin/env bash
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
UP="$ROOT/build/research/ios-redfin/phone/hmetal/upstream"
BENCH_REF="$ROOT/build/research/ios-redfin/phone/hmetal/bench"
OUT="$ROOT/build/hmetal/pilot"
SDK="/home/tritm/theos/sdks/iPhoneOS16.5.sdk"

CLANG="${CLANG:-clang-18}"
LLD="${LLD:-ld64.lld-18}"

[ -f "$ROOT/build/hmetal/libhakios-metal.a" ] || { echo "missing build/hmetal/libhakios-metal.a (run MESA=1 build.sh first)"; exit 1; }
[ -f "$ROOT/build/hmetal/mesa/hmesa.env" ] || { echo "missing build/hmetal/mesa/hmesa.env (run build-mesa-ios.sh first)"; exit 1; }
# shellcheck disable=SC1091
. "$ROOT/build/hmetal/mesa/hmesa.env"
B="$IOS_MESA_BUILD"

LIBS=()
for a in src/compiler/air/libair.a src/freedreno/ir3/libfreedreno_ir3.a src/freedreno/isa/libir3encode.a \
    src/freedreno/isa/libir3decode.a src/compiler/isaspec/libisaspec.a src/compiler/nir/libnir.a src/compiler/libcompiler.a \
    src/freedreno/fdl/libfreedreno_layout.a src/freedreno/common/libfreedreno_common.a src/util/libmesa_util.a \
    src/util/libmesa_util_sse41.a src/util/blake3/libblake3.a src/c11/impl/libmesa_util_c11.a; do
    [ -f "$B/$a" ] && LIBS+=("$B/$a")
done
LIBS+=(-lz -lm)

mkdir -p "$OUT/obj" "$OUT/HakiosMetal.bundle"

HAKIOS_COMMIT="2631f5d7d4f9d7322aca60991b34ba465dec343b"
CA_SHA="2f905fa6f74c956a20a93b629c09762efbbaa3797aa20e847029bbdfc8baf1aa"
CA_ORIG="$OUT/obj/HakiosMetalCA.orig.m"
CA_PATCHED="$OUT/obj/HakiosMetalCA.m"

if [ ! -s "$CA_ORIG" ]; then
    curl -fsSL -o "$CA_ORIG.tmp" "https://raw.githubusercontent.com/oosexgang/hakios-xnu-kernel/$HAKIOS_COMMIT/userland/src/HakiosMetalCA.m"
    mv "$CA_ORIG.tmp" "$CA_ORIG"
fi
echo "$CA_SHA  $CA_ORIG" | sha256sum -c --quiet
python3 "$BENCH_REF/plugin.py" "$CA_ORIG" "$CA_PATCHED"

python3 - "$CA_PATCHED" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
needle = '#include "hakios-metal/hakios_metal.h"'
assert needle in s, "missing hakios_metal.h include"
s = s.replace(needle, needle + '\n#include "picasso_bigstack.h"', 1)
open(p, "w").write(s)
PY

"$CLANG" -target arm64-apple-ios16.0 -isysroot "$SDK" \
    -x objective-c -fno-objc-arc -O2 -g -w \
    -I"$UP/include" -I"$HERE" \
    -c "$CA_PATCHED" -o "$OUT/obj/HakiosMetalCA.o"

UNDEF_ARGS=()
for s in open first_problem status formats variant_hook; do
    UNDEF_ARGS+=(-U "_native_bridge_metal_$s")
done

"$LLD" -arch arm64 -platform_version ios 16.0 16.5 -syslibroot "$SDK" \
    -bundle \
    "$OUT/obj/HakiosMetalCA.o" \
    "$ROOT/build/hmetal/libhakios-metal.a" \
    "${LIBS[@]}" \
    "${UNDEF_ARGS[@]}" \
    -framework Foundation -framework IOKit -framework IOSurface -framework Metal -framework CoreFoundation \
    -lc++ -lobjc -lSystem -adhoc_codesign \
    -o "$OUT/HakiosMetal.bundle/HakiosMetal"

cp "$BENCH_REF/Info.plist" "$OUT/HakiosMetal.bundle/Info.plist"

"$CLANG" -target arm64-apple-ios16.0 -isysroot "$SDK" \
    -x objective-c -fno-objc-arc -O2 -g -Wall -Wextra -Werror \
    -c "$HERE/picasso_m2shim.m" -o "$OUT/obj/picasso_m2shim.o"

"$LLD" -arch arm64 -platform_version ios 16.0 16.5 -syslibroot "$SDK" \
    -bundle \
    "$OUT/obj/picasso_m2shim.o" \
    -framework Foundation -framework CoreFoundation -framework Metal \
    -lobjc -lSystem -adhoc_codesign \
    -o "$OUT/NativeAdrenoMetal-shim"

file "$OUT/HakiosMetal.bundle/HakiosMetal" "$OUT/NativeAdrenoMetal-shim"
ls -la "$OUT/HakiosMetal.bundle/HakiosMetal" "$OUT/NativeAdrenoMetal-shim"
