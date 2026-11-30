#!/usr/bin/env bash
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
MESA_REF="$ROOT/build/research/ios-redfin/phone/hmetal/mesa"
W="$ROOT/build/hmetal/mesa"
SDK="/home/tritm/theos/sdks/iPhoneOS16.5.sdk"
MESON="${MESON:-/home/tritm/hakios-picasso/build/hakios-xnu-kernel/xnu-deps/build/mesa/venv/bin/meson}"
[ -x "$MESON" ] || MESON="$(command -v meson)"
VERSION="25.0.7"
SHA256="592272df3cf01e85e7db300c449df5061092574d099da275d19e97ef0510f8a6"
TAR="$W/mesa-$VERSION.tar.xz"

mkdir -p "$W"
if [ ! -s "$TAR" ]; then
    echo "hmesa: downloading mesa-$VERSION.tar.xz..."
    curl -fsSL -o "$TAR.tmp" "https://archive.mesa3d.org/mesa-$VERSION.tar.xz"
    mv "$TAR.tmp" "$TAR"
fi
echo "$SHA256  $TAR" | sha256sum -c --quiet

SRC="$W/src-ios/mesa-$VERSION"
B="$W/build-ios"
stamp="$( { cat "$MESA_REF"/*.patch; tar cf - -C "$MESA_REF" air hakios-drm; } | sha256sum | cut -c1-16 )"
if [ "$(cat "$SRC/.hmesa-patches" 2>/dev/null || true)" != "$stamp" ]; then
    echo "hmesa: unpacking Mesa $VERSION for ios (patches $stamp)"
    rm -rf "$W/src-ios" "$B"
    mkdir -p "$W/src-ios"
    tar xJf "$TAR" -C "$W/src-ios"
    for p in "$MESA_REF"/*.patch; do
        patch -s --no-backup-if-mismatch -d "$SRC" -p1 < "$p"
    done
    rm -rf "$SRC/src/compiler/air"
    cp -r "$MESA_REF/air" "$SRC/src/compiler/air"
    cp -r "$MESA_REF/hakios-drm" "$SRC/src/hakios-drm"
    echo "$stamp" > "$SRC/.hmesa-patches"
fi

cross="$W/ios16.cross"
cat > "$cross.new" <<EOF
[binaries]
c = '/usr/bin/clang-18'
cpp = '/usr/bin/clang++-18'
objc = '/usr/bin/clang-18'
ar = '/usr/bin/llvm-ar-18'
ranlib = '/usr/bin/llvm-ranlib-18'
strip = '/usr/bin/llvm-strip-18'
pkg-config = '/usr/bin/false'
[host_machine]
system = 'darwin'
subsystem = 'ios'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'
[properties]
needs_exe_wrapper = true
[built-in options]
c_args = ['-target', 'arm64-apple-ios16.0', '-isysroot', '$SDK', '-fstack-protector-strong']
cpp_args = ['-target', 'arm64-apple-ios16.0', '-isysroot', '$SDK', '-fstack-protector-strong', '-fuse-cxa-atexit']
objc_args = ['-target', 'arm64-apple-ios16.0', '-isysroot', '$SDK', '-fstack-protector-strong']
c_link_args = ['-target', 'arm64-apple-ios16.0', '-isysroot', '$SDK', '--ld-path=/usr/bin/ld64.lld-18', '-Wl,-arch,arm64,-platform_version,ios,16.0,16.5,-syslibroot,$SDK,-lSystem']
cpp_link_args = ['-target', 'arm64-apple-ios16.0', '-isysroot', '$SDK', '--ld-path=/usr/bin/ld64.lld-18', '-Wl,-arch,arm64,-platform_version,ios,16.0,16.5,-syslibroot,$SDK,-lSystem']
objc_link_args = ['-target', 'arm64-apple-ios16.0', '-isysroot', '$SDK', '--ld-path=/usr/bin/ld64.lld-18', '-Wl,-arch,arm64,-platform_version,ios,16.0,16.5,-syslibroot,$SDK,-lSystem']
EOF

if ! cmp -s "$cross.new" "$cross"; then
    mv "$cross.new" "$cross"
    rm -rf "$B"
else
    rm -f "$cross.new"
fi

unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS

if [ ! -f "$B/build.ninja" ]; then
    echo "hmesa: configuring meson..."
    "$MESON" setup "$B" "$SRC" --cross-file "$cross" --wrap-mode=nofallback \
        --buildtype=release -Db_ndebug=true -Dosmesa=true -Dshared-glapi=enabled \
        -Dplatforms= -Dgallium-drivers=softpipe,freedreno -Dfreedreno-kmds=msm -Dvulkan-drivers= \
        -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dllvm=disabled -Dopengl=true \
        -Dgles1=disabled -Dgles2=enabled -Dshader-cache=disabled -Dvalgrind=disabled \
        -Dlibunwind=disabled -Dglvnd=disabled -Dvideo-codecs= -Dtools= -Dgallium-vdpau=disabled \
        -Dgallium-va=disabled -Dgallium-xa=disabled -Dlmsensors=disabled -Dbuild-tests=false \
        -Dzstd=disabled -Dxmlconfig=disabled -Dexpat=disabled > "$W/setup-ios.log" 2>&1 || { tail -40 "$W/setup-ios.log"; exit 1; }
fi

ARCHIVES=(
    src/freedreno/ir3/libfreedreno_ir3.a
    src/freedreno/isa/libir3encode.a
    src/freedreno/isa/libir3decode.a
    src/compiler/isaspec/libisaspec.a
    src/compiler/nir/libnir.a
    src/compiler/libcompiler.a
    src/freedreno/fdl/libfreedreno_layout.a
    src/freedreno/common/libfreedreno_common.a
    src/util/libmesa_util.a
    src/util/libmesa_util_sse41.a
    src/util/blake3/libblake3.a
    src/c11/impl/libmesa_util_c11.a
    src/compiler/air/libair.a
)

ALL_TARGETS="$(ninja -C "$B" -t targets all 2>/dev/null | cut -d: -f1)"
TO_BUILD=()
for t in "${ARCHIVES[@]}"; do
    if grep -qxF "$t" <<< "$ALL_TARGETS"; then
        TO_BUILD+=("$t")
    else
        echo "hmesa: (no $t in $B)" >&2
    fi
done

echo "hmesa: building ${#TO_BUILD[@]} Mesa static archives..."
ninja -C "$B" "${TO_BUILD[@]}" > "$W/ninja-ios.log" 2>&1 || { grep -E "error:|FAILED:" "$W/ninja-ios.log" | head -30; exit 1; }

cat > "$W/hmesa.env" <<EOF
MESA_VERSION=$VERSION
IOS_MESA_SRC=$SRC
IOS_MESA_BUILD=$B
EOF

echo "hmesa: ios build ok ($B)"
ls -lh "$W/hmesa.env"
