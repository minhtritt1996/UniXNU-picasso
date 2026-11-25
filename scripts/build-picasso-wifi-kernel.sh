#!/usr/bin/env bash
# Incremental Linux builder: reuse the Raphael archive prepared for this XNU tree.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"
[[ $# == 0 ]] || { echo 'Usage: build-picasso-wifi-kernel.sh (no arguments)' >&2; exit 2; }
export UNIXNU_OUT="$root/out" UNIXNU_DEVICE="$root"
export PATH="/opt/unixnu-linux/bin:/opt/unixnu-linux/llvm/bin:$PATH"
work=out/picasso
raphael="$root/prebuilt/libRaphaelWifi.a"
ath10k="$root/wifi-ath10k/prebuilt/ath10k.o"
export NOVATEK_TOUCH_FW="${NOVATEK_TOUCH_FW:-$root/$work/novatek/firmware.bin}"
export ADRENO620_FW_DIR="${ADRENO620_FW_DIR:-$root/$work/gpu-firmware}"
for path in "$raphael" "$ath10k" "$NOVATEK_TOUCH_FW"; do
    [[ -s "$path" ]] || { printf 'Missing required input: %s\n' "$path" >&2; exit 1; }
done
[[ -d "$ADRENO620_FW_DIR" ]] || { echo 'Missing Adreno firmware directory' >&2; exit 1; }
export RAPHAEL_ARCHIVES="-Wl,-force_load,$raphael -Wl,-force_load,$ath10k"
XNU_BOOTSTRAP=0 XNU_RAPHAEL_WIFI=0 python3 ./unixnu kernel --skip-preflight
python3 - "$work/kernel/kernel.macho" <<'PY'
from pathlib import Path
import sys

kernel = Path(sys.argv[1]).read_bytes()
required = (b'raphael WiFi deferred init', b'THE NETWORK OF THE FILE IS JOINED')
if not all(marker in kernel for marker in required) or b'WCN3990-HIF:' in kernel:
    raise SystemExit('Wrong Wi-Fi stack in prelinked kernel; do not package or boot it')
print('Verified Raphael/ath10k in prelinked kernel')
PY
