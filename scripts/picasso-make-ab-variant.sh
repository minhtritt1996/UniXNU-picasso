#!/usr/bin/env bash
# picasso-make-ab-variant.sh NAME KERNEL|- SCANOUT(0|1)  -- run inside the builder container from the repo root
set -euo pipefail
name=$1 kernel=$2 scan=$3
base=out/picasso/wifi-ab-1125/metal-client
dst=out/bringup-ab/img-$name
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
