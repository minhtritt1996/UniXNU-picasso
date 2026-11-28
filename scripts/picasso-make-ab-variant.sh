#!/usr/bin/env bash
# picasso-make-ab-variant.sh NAME KERNEL|- SCANOUT(0|1)  -- run inside the builder container from the repo root
set -euo pipefail
name=$1 kernel=$2 scan=$3
base=out/picasso/wifi-ab-1125/metal-client
dst=out/bringup-ab/img-$name
# Release-based kernel/boot-arg images should use scripts/picasso-release-test-image.py.
# This legacy A/B helper may only reuse base/payload.img when it is byte-identical
# to the ramdisk inside base/boot.img; otherwise it is stale experiment state.
python3 - "$base/boot.img" "$base/payload.img" <<'PAYLOAD_GUARD'
import struct, sys
boot = open(sys.argv[1], 'rb').read()
payload = open(sys.argv[2], 'rb').read()
assert boot[:8] == b'ANDROID!', 'base boot image is not ANDROID!'
ks, _ka, rs, _ra, _ss, _sa, _tags, page, hv, _osv = struct.unpack_from('<10I', boot, 8)
assert hv == 1, 'unsupported boot image header'
pages = lambda n: (n + page - 1) // page * page
off = page + pages(ks)
assert boot[off:off + rs] == payload, 'base payload.img does not match ramdisk inside base boot.img'
PAYLOAD_GUARD
rm -rf "$dst"; mkdir -p "$dst"; chmod 700 "$dst"
cp "$base/payload.img" "$dst/payload.img"
if [[ $kernel != - ]]; then
    mcopy -o -i "$dst/payload.img" "$kernel" ::/EFI/UniXNU/Payloads/kernel.macho
fi
if [[ $scan == 1 ]]; then
    mtype -i "$dst/payload.img" ::/EFI/UniXNU/unixnu.toml > "$dst/.toml"
    python3 - "$dst/.toml" <<'PY'
import sys, tomllib
p = sys.argv[1]
text = open(p).read()
old, new = ' wcn3990-hif-post=1 ', ' sheng-dpu-scanout=2 '
assert text.count(old) == 1, 'expected exactly one wcn3990-hif-post token'
text = text.replace(old, new)
args = tomllib.loads(text)['entry'][0]['args']
assert len(args.encode()) < 1023 and 'sheng-dpu-scanout=2' in args.split()
open(p, 'w').write(text)
print('args bytes', len(args.encode()))
PY
    mcopy -o -i "$dst/payload.img" "$dst/.toml" ::/EFI/UniXNU/unixnu.toml
    rm -f "$dst/.toml"
fi
python3 "$(dirname "$0")/picasso-splice-bootimg.py" "$base/boot.img" "$dst/payload.img" "$dst/boot.img"
mcopy -n -i "$dst/payload.img" ::/EFI/UniXNU/Payloads/kernel.macho "$dst/.k"
sha256sum "$dst/.k" | sed 's/ .*/  payload-kernel/'
rm -f "$dst/.k"
chmod 600 "$dst"/*
chown -R 1000:1000 "$dst"
