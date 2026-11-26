# kd439 audio bring-up evidence (2026-11-27)

## Source integration

Commits on `kd439-bringup-ab`:

- `13aaac3 audio: port Picasso ADSP runtime and kernel audio service`
- `1ce320b audio: add signed HAL payload and scoped addon access`
- `7b0c6e6 audio: add signed speaker validation tool and boot harness`

The ADSP port uses the YinCQL PIL ordering: modem-firmware validation,
AOP handshaking, RPMh proxy votes through the shared APPS owner, PAS
INIT/MEM_SETUP/AUTH, SMP2P ready/fatal observation, GLINK/APR, TFA9874 playback,
and authenticated-client microphone capture. The GPU PAS lease/shared interrupt
resume behavior was aligned so ADSP cannot reuse a corrupted TZ transaction.

The XNU addon installer no longer requires an exact four-file audio-only addon.
It detects these four entries inside the combined SSH/WebKit/GPU addon, mounts
the patched `VirtualAudio.plugin`, then union-mounts the PicassoAudio HAL:

- `audio/PicassoAudio.driver/Info.plist` mode 0644
- `audio/PicassoAudio.driver/PicassoAudio` mode 0755
- `audio-route/VirtualAudio.plugin/Info.plist` mode 0644
- `audio-route/VirtualAudio.plugin/VirtualAudio` mode 0755

The IOKit compatibility grant is scoped to provider `PicassoAudio`, client
`PicassoAudioUserClient`, type zero, current task, platform binary, and codesign
identity `com.apple.mediaserverd`.

## Build and payload artifacts

Kernel build command was the Wi-Fi-specific incremental builder inside
`unixnu-kd439-builder`, `scripts/build-picasso-wifi-kernel.sh`, because the
plain kernel command does not force-load `prebuilt/libRaphaelWifi.a`; that was
the cause of the earlier `_picasso_wifi_down_stage` final-link failure.

- `out/picasso/kernel/kernel.macho`
  SHA256 `b4b0df498ea2f1a4af58966448ff8ea0229702d374c66ff0cddc2a525b27bf7c`
- audio HAL cdhash `87f46116027ea97cf72efb09e824638df73bff7b`
- patched VirtualAudio cdhash `a84ab9ef065500610b55118bb506254825e47253`
- picasso-tone cdhash `90a77b561a2194858d549f60f73c6f24a351e85f`
- final 934-entry addon SHA256
  `685b6cc7345d22d58cfcfe75109e0b7d19b3ed0b601edffd07430d454fb55c3f`
- final 80-entry trustcache SHA256
  `a1c7901366ee2fe5e6a93af4510965518d4bcb6acbbe282752a7a19972f736ce`
- RAM-boot image `out/picasso/boot/boot-kd439-audio-v2.img`
  SHA256 `487ebebe3bee8b2339989e047c022f7f96a3d74b7f4ec5961e172f08cb36b470`

The payload was read back and verified byte-for-byte: kernel, addon and
trustcache hashes match the intended artifacts; the addon contains all four
audio files plus `audio-tools/picasso-tone`; the trustcache contains all three
new cdhashes. Trust entries in the existing third Picasso module remain sorted
and use flags `02000000`.

## Host validation already run

- Final XNU link and prelink completed, with the builder's Raphael/ath10k
  marker verification passing.
- `scripts/check-picasso-audio-properties.py` passed normal and ASan/UBSan
  runs when pointed at the local SDK/header inputs.
- The non-sanitized production ADSP boot/PAS fixtures completed 45 logs before
  the ASan variant hung in this host environment. The logs include the exact
  ready transition:
  `PICASSO_ADSP boot stage=ready authenticated=1 ready=1 handover=0 pcm=0`
  and PAS x6 resume/argument validation passing.
- `scripts/build-picasso-audio-tone.py` reproducibly generated bit-identical
  addon/trustcache artifacts on two independent runs.

## Hardware validation plan

`scripts/validate-picasso-audio-boot.sh` is ready. It RAM-boots
`boot-kd439-audio-v2.img` (never flashes), captures `/dev/ttyACM0`, checks for:

- `PICASSO_AUDIO addon mask=15`
- `PICASSO_ADSP firmware validated=1`
- `PICASSO_ADSP boot stage=ready authenticated=1 ready=1`
- `PICASSO_AUDIO published=1`
- `PICASSO_AUDIO client-init`

It then uses SSH to verify the installed files and run
`/private/var/ngpu/audio-tools/picasso-tone`, a signed AudioQueue 880 Hz,
48 kHz, stereo, five-second PCM validation executable. Kernel playback/session
lines during that externally supplied stream are the end-to-end speaker-path
evidence; audible confirmation still requires someone near the device.

## Current blocker

At 06:24-06:44 local time the phone was completely absent from USB: no Qualcomm
`lsusb` entry, no fastboot serial `f9f3d7b0`, and no `/dev/ttyACM*`. It had
likely discharged. The boot image and automation are ready, but no audio-enabled
kernel has run on hardware yet, so speaker playback and microphone capture are
not validated.

## Bluetooth phase-2 notes (analysis only)

Reference merge `a8916c9` contains a large WCN3990 stack under
`drivers/PicassoBluetooth`, plus package glue `PicassoBluetooth.cpp`,
`PicassoBluetoothPower.cpp`, and `PicassoBluetoothBoard.h`. The kernel build
compiles `PicassoBluetooth*.cpp`, `qbt_core.c`, `qbt_linux.c`, `qbt_geni.c`,
`qbt_transport.c`, `PicassoBtFirmware.c`, and `btqca.c` into the display/state
archive. Userland extraction/patching is much larger than the audio HAL:
`bluetoothd`, `BlueTool`, `PicassoBTType0.dylib`, `PicassoBTAudio.dylib`, and a
patched signed `BTAudioHALPlugin.driver` are all trust-managed payload entries.

Power interaction risk is real. `PicassoBluetoothPower.cpp` votes SPMI/RPMh
rails `smpa4`, `ldoc2`, `ldoc10`, and `ldoa14` through the same shared APPS
RPMh owner used by ADSP. It intentionally retains vote floors after acquisition
because aggregate RPMh state cannot prove inherited ownership. Bluetooth also
uses UART/GENI, SMMU SID `0x4e3`, firmware files, and WCN combo-chip sequencing
that must not regress the already-working Wi-Fi stack. Do not start implementation
until speaker playback is validated and a Wi-Fi regression check is part of the
acceptance criteria.
