#!/usr/bin/env bash
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
UP="$ROOT/build/research/ios-redfin/phone/hmetal/upstream"
BENCH_REF="$ROOT/build/research/ios-redfin/phone/hmetal/bench"
OUT="$ROOT/build/hmetal/bench"
SDK="/home/tritm/theos/sdks/iPhoneOS16.5.sdk"

CLANG="${CLANG:-clang-18}"
LLD="${LLD:-ld64.lld-18}"
LLVM_AS="${LLVM_AS:-llvm-as-18}"

mkdir -p "$OUT/obj"

# 1. Build hmbench.metallib from hakios-metal's MIT AIR kernels
for k in tri_attr_vs tri_tex_fs tri_color_fs; do
    "$LLVM_AS" "$UP/tools/kernels/$k.ll" -o "$OUT/obj/$k.bc"
done
python3 "$BENCH_REF/mkmetallib.py" "$OUT/hmbench.metallib" \
    "tri_attr_vs:vertex:$OUT/obj/tri_attr_vs.bc" \
    "tri_tex_fs:fragment:$OUT/obj/tri_tex_fs.bc" \
    "tri_color_fs:fragment:$OUT/obj/tri_color_fs.bc"

# 2. Patch hmbench.m copy for Picasso bundle paths (keep build/research/ios-redfin/ read-only)
cp "$BENCH_REF/hmbench.m" "$OUT/obj/hmbench.m"
python3 - "$OUT/obj/hmbench.m" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()

s = s.replace(
    'const char *libpath = "/var/local/hmetal/hmbench.metallib"',
    'const char *libpath = "/System/Library/Extensions/hmbench.metallib"',
    1
)
s = s.replace(
    'snprintf(lp, sizeof(lp), "/var/local/hmetal/bench-%s.log", which);',
    'snprintf(lp, sizeof(lp), "/tmp/hmbench-%s.log", which);',
    1
)
old_dev = '''\t\tconst char *bundlePath, *className;
\t\tif (!strcmp(which, "m2v")) {
\t\t\tbundlePath = "/System/Library/Extensions/SweetMetal2.bundle";
\t\t\tclassName = "SweetMTL2Device";
\t\t} else {
\t\t\tbundlePath = "/var/local/hmetal/HakiosMetal.bundle";
\t\t\tclassName = "HakiosMetalDevice";
\t\t\tsetenv("HAKIOS_METAL_ALL", "1", 1);     /* bench/plugin.py: the device for this process too, not backboardd alone */
\t\t\tif (!getenv("HAKIOS_METAL_CACHE")) {
\t\t\t\tmkdir("/var/local/hmetal/cache", 0777);
\t\t\t\tsetenv("HAKIOS_METAL_CACHE", "/var/local/hmetal/cache", 1);
\t\t\t}
\t\t}'''
new_dev = '''\t\tconst char *bundlePath, *className;
\t\tif (!strcmp(which, "m2v")) {
\t\t\tbundlePath = "/System/Library/Extensions/NativeAdrenoMetal.bundle/NativeAdrenoMetal.real";
\t\t\tclassName = "NativeAdrenoMetalDevice";
\t\t} else {
\t\t\tbundlePath = "/System/Library/Extensions/HakiosMetal.bundle";
\t\t\tclassName = "HakiosMetalDevice";
\t\t\tsetenv("HAKIOS_METAL_ALL", "1", 1);
\t\t\tif (!getenv("HAKIOS_METAL_CACHE")) {
\t\t\t\tmkdir("/tmp/hmbench-cache", 0777);
\t\t\t\tsetenv("HAKIOS_METAL_CACHE", "/tmp/hmbench-cache", 1);
\t\t\t}
\t\t}'''
assert old_dev in s, "device block not found"
s = s.replace(old_dev, new_dev, 1)

old_load = '''\t\tNSBundle *bundle = [NSBundle bundleWithPath:@(bundlePath)];
\t\tNSError *err = nil;
\t\tif (!bundle || ![bundle loadAndReturnError:&err]) {
\t\t\tsay("hmbench: bundle %s does not load: %s\\n", bundlePath, err ? err.description.UTF8String : "no bundle");
\t\t\treturn 1;
\t\t}
\t\tClass cls = NSClassFromString(@(className));'''
new_load = '''\t\tNSError *err = nil;
\t\tClass cls = Nil;
\t\tif (!strcmp(which, "m2v")) {
\t\t\tvoid *h = dlopen(bundlePath, RTLD_NOW);
\t\t\tif (!h) {
\t\t\t\tsay("hmbench: dlopen %s failed: %s\\n", bundlePath, dlerror() ?: "unknown");
\t\t\t\treturn 1;
\t\t\t}
\t\t\tcls = (__bridge Class)dlsym(h, "OBJC_CLASS_$_NativeAdrenoMetalDevice");
\t\t} else {
\t\t\tNSBundle *bundle = [NSBundle bundleWithPath:@(bundlePath)];
\t\t\tif (!bundle || ![bundle loadAndReturnError:&err]) {
\t\t\t\tsay("hmbench: bundle %s does not load: %s\\n", bundlePath, err ? err.description.UTF8String : "no bundle");
\t\t\t\treturn 1;
\t\t\t}
\t\t\tcls = NSClassFromString(@(className));
\t\t}'''
assert old_load in s, "load block not found"
s = s.replace(old_load, new_load, 1)

open(p, "w").write(s)
PY

# 3. Compile & link hmbench for iOS 16 arm64
"$CLANG" -target arm64-apple-ios16.0 -isysroot "$SDK" \
    -x objective-c -fobjc-arc -O2 -g -Wall -Wno-deprecated-declarations \
    -c "$OUT/obj/hmbench.m" -o "$OUT/obj/hmbench.o"

"$LLD" -arch arm64 -platform_version ios 16.0 16.5 -syslibroot "$SDK" \
    "$OUT/obj/hmbench.o" \
    -framework Foundation -framework Metal -framework IOSurface -framework IOKit -framework CoreFoundation \
    -lobjc -lSystem -adhoc_codesign \
    -o "$OUT/hmbench"

file "$OUT/hmbench"
ls -la "$OUT/hmbench" "$OUT/hmbench.metallib"
