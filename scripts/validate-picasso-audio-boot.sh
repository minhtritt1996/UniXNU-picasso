#!/usr/bin/env bash
# RAM-boot validation helper for the Picasso audio image. Never flashes.
set -u
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
IMAGE=${1:-$ROOT/out/picasso/boot/boot-kd439-audio-v2.img}
SECONDS_TO_CAPTURE=${2:-180}
SERIAL=${PICASSO_FASTBOOT_SERIAL:-f9f3d7b0}
IP=${PICASSO_DEVICE_IP:-10.14.41.166}
STAMP=$(date +%Y%m%d-%H%M%S)
LOGDIR=$ROOT/out/picasso/logs
if ! mkdir -p "$LOGDIR" 2>/dev/null || [ ! -w "$LOGDIR" ]; then LOGDIR=$ROOT/build/logs; fi
mkdir -p "$LOGDIR"
LOG=$LOGDIR/audio-boot-$STAMP.log
SUMMARY=$LOGDIR/audio-boot-$STAMP.summary
[ -s "$IMAGE" ] || { echo "missing boot image: $IMAGE" >&2; exit 2; }
fastboot devices | grep -q "^$SERIAL" || { echo "fastboot serial $SERIAL is not present" >&2; exit 3; }
echo "image=$IMAGE" | tee "$SUMMARY"
sha256sum "$IMAGE" | tee -a "$SUMMARY"
(
  for _ in $(seq 1 600); do
    [ -e /dev/ttyACM0 ] && break
    sleep 0.2
  done
  if [ -e /dev/ttyACM0 ]; then
    stty -F /dev/ttyACM0 raw -echo 2>/dev/null || true
    timeout "$((SECONDS_TO_CAPTURE + 90))" cat /dev/ttyACM0
  fi
) >"$LOG" 2>&1 &
CAPTURE_PID=$!
echo "fastboot boot starting; log=$LOG"
fastboot boot "$IMAGE" || { kill "$CAPTURE_PID" 2>/dev/null || true; exit 4; }
# Let the boot, userspace, Wi-Fi and audio services come up while capture remains open.
sleep "$SECONDS_TO_CAPTURE"
# Optionally rerun the signed userclient tone/capture helper when Wi-Fi/ssh is available.
echo '--- ssh tone validation ---' | tee -a "$SUMMARY"
SSH_OK=0
for _ in $(seq 1 30); do
  if timeout 4 ssh -o BatchMode=yes -o ConnectTimeout=2 -o StrictHostKeyChecking=no "root@$IP" 'echo ssh-ok' >/tmp/picasso-audio-ssh.out 2>/tmp/picasso-audio-ssh.err; then SSH_OK=1; break; fi
  sleep 2
done
if [ "$SSH_OK" = 1 ]; then
  echo 'PASS ssh reachable' | tee -a "$SUMMARY"
  timeout 8 ssh -o BatchMode=yes -o StrictHostKeyChecking=no "root@$IP" 'ls -l /private/var/ngpu/audio-tools/picasso-tone /private/var/ngpu/audio/PicassoAudio.driver/PicassoAudio /private/var/ngpu/audio-route/VirtualAudio.plugin/VirtualAudio' 2>&1 | tee -a "$SUMMARY"
  timeout 15 ssh -o BatchMode=yes -o StrictHostKeyChecking=no "root@$IP" '/private/var/ngpu/audio-tools/picasso-tone' >/tmp/picasso-tone.out 2>&1
  TONE_RC=$?
  cat /tmp/picasso-tone.out | tee -a "$SUMMARY"
  echo "tone_rc=$TONE_RC" | tee -a "$SUMMARY"
else
  echo 'MISS ssh reachable' | tee -a "$SUMMARY"
  cat /tmp/picasso-audio-ssh.err 2>/dev/null | tail -5 | tee -a "$SUMMARY"
fi
# Capture asynchronous kernel/userclient lines emitted during playback, then close.
sleep 8
kill "$CAPTURE_PID" 2>/dev/null || true
wait "$CAPTURE_PID" 2>/dev/null || true
{
  echo '--- required kernel evidence ---'
  for pattern in \
    'PICASSO_AUDIO addon mask=15' \
    'PICASSO_ADSP firmware validated=1' \
    'PICASSO_ADSP boot stage=ready authenticated=1 ready=1' \
    'PICASSO_AUDIO published=1' \
    'PICASSO_AUDIO client-init' \
    'PICASSO_AUDIO_TONE spawn error=0'; do
    if grep -F "$pattern" "$LOG" >/dev/null 2>&1; then echo "PASS $pattern"; else echo "MISS $pattern"; fi
  done
  if grep -E 'PICASSO_AUDIO session=.*submitted=[1-9][0-9]*.*complete=1 drained=1 clean=1 error=0' "$LOG" >/dev/null 2>&1; then
    echo 'PASS playback DMA session completed cleanly'
  else
    echo 'MISS playback DMA session completed cleanly'
  fi
  if grep -E 'PICASSO_MIC stopped .*frames=[1-9][0-9]* delivered=[1-9][0-9]* gaps=[0-9]+ clean=1' "$LOG" >/dev/null 2>&1; then
    echo 'PASS microphone capture stopped cleanly with delivered frames'
  else
    echo 'MISS microphone capture stopped cleanly with delivered frames'
  fi
  echo '--- audio/adsp lines ---'
  grep -E 'PICASSO_(AUDIO|ADSP)|AudioServerPlugIn|mediaserverd|glink|apr' "$LOG" 2>/dev/null | tail -200 || true
} | tee -a "$SUMMARY"
echo "summary=$SUMMARY"
