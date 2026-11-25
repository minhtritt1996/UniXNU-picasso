#!/usr/bin/env bash
# RAM-boot one image and measure frame pacing under console-driven swipes.
#   picasso-frame-test.sh BOOT_IMG LOG
# Uses fastboot boot only. Requires a kernel with the swipe-x/swipe-y console
# commands. Nobody should touch the screen: a physical contact stops the plan.
set -uo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
image=$1 log=$2 port=/dev/ttyACM0
cdc() { python3 "$root/scripts/picasso-cdc-command.py" --port "$port" --command "$1" \
        --duration "${2:-3}" --output "$3" --no-stdout >/dev/null 2>&1; }
fresh_port() {
    for _ in $(seq 1 90); do
        [ -e "$port" ] && [ $(( $(date +%s) - $(stat -c %Y "$port") )) -lt 60 ] && return 0
        sleep 1
    done
    return 1
}
to_fastboot() {
    fastboot devices | grep -q fastboot && return 0
    local reply
    for n in 1 2 3; do
        reply=$(mktemp); cdc reboot-fastboot 3 "$reply"
        grep -aq 'reboot-fastboot requested' "$reply" && { rm -f "$reply"; break; }
        rm -f "$reply"; sleep 2
    done
    for _ in $(seq 1 45); do fastboot devices | grep -q fastboot && return 0; sleep 1; done
    # Fell through to the Linux boot: its console accepts "reboot bootloader".
    stty -F "$port" raw -echo 2>/dev/null && printf 'reboot bootloader\r\n' > "$port"
    for _ in $(seq 1 45); do fastboot devices | grep -q fastboot && return 0; sleep 1; done
    return 1
}
to_fastboot || { echo 'no fastboot device'; exit 1; }
fastboot boot "$image" >/dev/null 2>&1 || { echo 'fastboot boot failed'; exit 1; }
sleep 10
fresh_port || { echo 'console did not return'; exit 1; }
stty -F "$port" raw -echo
timeout 900 cat "$port" > "$log" 2>/dev/null &
for _ in $(seq 1 60); do grep -aq 'PICASSO_FRAME_RATE pid=[0-9]* reason=installed' "$log" && break; sleep 2; done
sleep 120
# A second reader on the port takes part of the output, so stop the boot
# logger and let each command record its own window.
kill %1 2>/dev/null; wait 2>/dev/null
# The first command after boot can arrive behind stale console bytes.
for _ in 1 2 3; do cdc status 2 "$log.status"; grep -aq "command 'status'" "$log.status" && break; done
cdc swipe-y 8 "$log.unlock"
grep -aq 'swipe requested' "$log.unlock" || { echo 'unlock swipe not accepted'; exit 1; }
# The first burst after boot wakes the compositor; measure from the second.
cdc swipe-y 8 "$log.warm"
for round in 1 2; do cdc swipe-x 12 "$log.swipe$round"; done
cdc ps 4 "$log.ps"
python3 - "$log.swipe1" "$log.swipe2" <<'PY'
import re, statistics, sys
text = ''.join(open(path, errors='ignore').read() for path in sys.argv[1:])
start = text.find('PICASSO_HID request swipes=8 horizontal=1')
if start < 0:
    sys.exit('no horizontal swipe request in the log')
window = text[start:]
periods = [int(p) / 1000 for p in re.findall(r'PICASSO_DPU_FRAME n=\d+ period_us=(\d+)', window)]
gpu = [(int(m), int(b)) for m, b in re.findall(r'PICASSO_GPU dcvs: ack_mhz=(\d+) busy_permille=(\d+)', window)]
touch = re.findall(r'PICASSO_HID swipe=(\d+) reports=(\d+)', window)
print(f'swipes done={len(touch)} frame windows={len(periods)}')
if periods:
    print('period_ms per 30 flips:', ' '.join(f'{p:.1f}' for p in periods))
    print(f'median {statistics.median(periods):.1f} ms ({1000 / statistics.median(periods):.0f} fps), '
          f'best {min(periods):.1f} ms, worst {max(periods):.1f} ms')
if gpu:
    print('gpu ack_mhz/busy_permille:', ' '.join(f'{m}/{b}' for m, b in gpu))
PY
