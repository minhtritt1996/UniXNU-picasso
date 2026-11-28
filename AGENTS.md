# UniXNU-picasso-kd439 — Agent Operational Knowledge

Read HANDOFF-DEVIN.md first for full context. This file holds the operational facts that must never be re-discovered the hard way.

## Building (the ONLY correct way)

Builds run inside the persistent docker container `unixnu-kd439-builder` (image `unixnu-builder-snap`). The cross toolchain lives ONLY inside that image at `/opt/unixnu-linux` — it does not exist on the host. Do not attempt host builds; do not install toolchains on the host.

```bash
# if the container is stopped: docker start unixnu-kd439-builder
docker exec unixnu-kd439-builder bash -lc '
  cd <repo-path> && \
  PATH=/opt/unixnu-linux/bin:/opt/unixnu-linux/llvm/bin:$PATH \
  NOVATEK_TOUCH_FW=<repo-path>/out/picasso/novatek/firmware.bin \
  ADRENO620_FW_DIR=<repo-path>/out/picasso/gpu-firmware \
  python3 ./unixnu kernel --skip-preflight
'
```

- `python3 ./unixnu` because the script lacks the execute bit.
- The container may write root-owned files into `.cache`/`out` — this is a known pre-existing condition. Work around with user-owned copies when needed; do not delete root-owned trees blindly.
- Boot image packing: see HANDOFF-DEVIN.md section 3 (uses `UniXNU-picasso/uefi/SILICIUM_UEFI.fd` and `unixnu/prebuilt/device-tree.dtb`).

## Release-based test-image packaging (mandatory)

- NEVER splice a test kernel into a payload copied from `out/...`, `build/...`, or a previous experiment. For release-based tests, the payload MUST be extracted from the exact base boot image in the same packaging run. This invariant exists because stale-payload packaging once brought back the old 60 Hz/status-bar UI regression while testing Wi-Fi.
- Use `scripts/picasso-release-test-image.py` for release-based test images. Example:
  ```bash
  python3 scripts/picasso-release-test-image.py \
    --base release/boot-w22-final.img \
    --kernel out/picasso/kernel/kernel.macho \
    --output build/<name>/<name>.img \
    --set-arg wifiband=5 --drop-arg net_ports \
    --require-arg wifi=1 --require-arg wifiband=5
  ```
- The script validates the base image ID, payload provenance, boot-arg length/duplicates, kernel/config round-trip hashes, recomputed boot image ID, and writes `<image>.manifest.json`. Do not boot a release-based test image without this manifest or an equivalent explicit validation record.
- Do not add any `sheng-vsync=` override in release-based images unless the user explicitly asks for that experiment; the script rejects it by default.
- The older full payload recipe in HANDOFF-DEVIN.md is for reconstructing a payload intentionally, not for quick kernel/boot-arg test images.

## Device access

- RAM-boot only: `fastboot boot <image>`. NEVER flash. Fastboot serial `f9f3d7b0`.
- Reboot to fastboot without buttons: `python3 scripts/picasso-cdc-command.py --port /dev/ttyACM0 --command reboot-fastboot --duration 3`.
- CDC console: `/dev/ttyACM0`; run `stty -F /dev/ttyACM0 raw -echo` first. If the port seems dead, check for zombie `measure/capture.py` processes holding it — kill them before concluding anything.
- SSH when booted: `root@10.14.41.166` (Wi-Fi dependent).
- UI automation: `scripts/picasso-ui.py` (shot/tap/swipe/type/wait-change, auto-detects port).
- The rootfs has NO `launchctl`, no `uptime`, no `sort`. Runtime process control: SIGSTOP freezes a daemon without triggering launchd respawn (kill alone respawns).

## Measurement pitfalls (hard-won)

- Synthetic input injection paces ~5x slower than intended (~72ms/report instead of ~15ms) — apparent finger velocity too low for correct gesture recognition. Frame-production latency measured with slow input overestimates real-finger latency.
- No-flip gaps during STATIC content are not hitches. Only gaps with actively moving input count.
- `PICASSO_DISPLAY event=11` fields print in HEX (`%llx`): `b=78` means 0x78=120 decimal, not 78 Hz.
- PICASSO_DPU_STALL lines only appear for gaps >40ms — they are not a frame count.

## Continuity

`docs/evidence/kd439-120hz-investigation.md` is the canonical investigation log — read it before duplicating prior analysis. Key milestones there: 120Hz scanout proof (119.877Hz frame counter), GPU completion interrupt fix, IOSurface fastcreate 4-byte prelink repair.
