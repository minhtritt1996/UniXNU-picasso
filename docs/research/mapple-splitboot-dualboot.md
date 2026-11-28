# Open Mapple `mapple_splitboot` — research notes for Linux + iOS dual boot on picasso

Date: 2026-11-27  
Source repositories inspected locally under `build/research/`:

- `open-mapple/mapple_splitboot` @ `e496a55a6182` (2026-11-14)
- `open-mapple/manifest` @ `52602bc`
- `open-mapple/mapple_loader` @ `c716e66`
- `open-mapple/xnu_kernel_qcom_common` @ `4d974a9`
- `open-mapple/xnu_kernel_qcom_sm7150` @ `5a31ea4`
- `open-mapple/xnu_device_xiaomi_sweet` @ `310adf8`
- `open-mapple/mapple_device_setup_scripts` @ `fe40b4d`
- `criollojoel10/hakios-begonia` @ `913b2aa` (closest Linux+XNU dual-boot prior art)

## Executive conclusion

`mapple_splitboot` is **not a ready dual-boot solution for picasso**, and it is not primarily “Linux + iOS” in the phone-linux sense. It is an **Android + iOS** dual-boot system for Open Mapple's MediaTek realme 8i port. Nevertheless, its core design is highly relevant:

1. carve a raw XNU/system partition out of the end of `userdata`;
2. keep the normal OS boot image in the boot partition;
3. replace the kernel inside that boot image with a small chainloader plus the original Linux kernel Image;
4. let the chainloader choose Linux/Android or XNU at every boot;
5. preserve enough state/logging to recover and uninstall safely.

For picasso, the **idea transfers**, but the implementation does not. The MediaTek loader is platform-specific; Open Mapple's Qualcomm support is explicitly **build-only and never booted by the project**. A picasso implementation should reuse the architecture and safety engineering, not copy the MT6781 code blindly.

The closest public prior art for the user's exact goal is not Open Mapple itself but `criollojoel10/hakios-begonia`: it explicitly targets an existing **Arch Linux ARM + Phosh** installation dual-booting with XNU on a MediaTek phone. That project is also not hardware-proven yet, but its design confirms the correct model: Linux stays the default OS, XNU is a one-shot or menu-selected payload, and logs/control state are stored in a place both systems can read.

## What `mapple_splitboot` actually contains

### 1. GPT carving

Files: `tools/gpt-carve.py`, `installer/split.c`

The installer shrinks `userdata` from the end and creates a new partition, normally `xnusys`, aligned to 1 MiB. In the installer path the default size is 22 GiB. It writes both primary and secondary GPT copies and validates header CRCs, entry CRCs, overlap, ordering and usable-sector bounds.

Important destructive behavior:

- zeroes the start of `userdata` (64 MiB) and `metadata`;
- zeroes the first MiB of `xnusys`;
- zeroes the saved-area header;
- zeroes the final MiB used as a boot-args record;
- Android is expected to set up userdata again afterwards.

So installation is intentionally data-destroying for Android/userdata. For a picasso Linux installation, the same operation could destroy the Linux root depending on where it lives. The picasso design must avoid carving the active `linux`/`denial` root partition without a backup or use a separate partition/SD card.

### 2. Chainboot image format

File: `tools/chainboot.py`

The stock boot image is an Android boot image v2. Its kernel is replaced by gzip of:

```text
chainloader program, padded to 0x40000
original uncompressed Linux kernel Image
optional XNU payload ("XNUP"), 16-aligned
```

The original boot image header, cmdline, ramdisk, dtb and most metadata are preserved. The loader's own ARM64 header receives:

- original Linux Image length in `res2` / offset `0x28`;
- payload offset in `res3` / offset `0x30`;
- a covering `image_size`.

When the bootloader jumps to what it believes is the kernel, it actually runs the chainloader. The chainloader can either copy the original Linux Image to the expected load address and jump to it, or start XNU.

This mechanism is OS-agnostic. It can chain Android's Linux kernel, mainline Linux, or another ARM64 kernel image as long as the boot image layout, load address, DTB and machine constraints are correct.

Device-specific hardcoded limit in this file: 32 MiB boot partition for the X6826B. Picasso's boot partition size and fastboot RAM-boot behavior must be checked independently; do not reuse this constant.

### 3. Installer state machine and recovery design

File: `installer/split.c`

Three verbs:

- `split-carve DISK [--size GiB] [--check]`
- `split-chain DISK BOOT LOADER PAYLOAD`
- `split-uninstall DISK BOOT [--check]`

Notable safety design:

- dry-run/check modes;
- mount/holder detection through sysfs and device-mapper before touching partitions;
- rollback journal in memory: after the first dangerous write, failure attempts to restore overwritten bytes in reverse order;
- kernel partition-view manipulation through BLKPG so recovery does not format stale extents;
- stock boot image saved into a checksummed `mapple-saved` area inside the tail of `xnusys`;
- chained image also recorded with size+SHA-256;
- uninstall refuses to restore boot if the current chained boot is not the exact image this installer made;
- uninstall restores the GPT byte-for-byte when possible;
- `installer/split-test.py` performs dry-run failure injection at every write and verifies rollback.

This is the most valuable part to copy for picasso: not the constants, but the **transactional installer discipline**.

### 4. Boot menu and runtime selection

Files: `mapple_loader/mtk/loader/mtkloader.c`, `splitmenu.h`, `mtkroot.h`

On the realme 8i, `SPLIT_MENU` implements a boot menu:

- options are Android or iOS;
- volume keys move selection;
- Power starts the selected entry;
- timeout boots the default;
- `mp_menu_default=android|ios`, `mp_menu_secs=N`, `mp_menu_pmic=0|1` can come from payload cmdline or the boot-args record;
- a one-shot pmsg flag can request XNU;
- before allowing iOS, `root_check()` verifies a complete HFS+/HFSX volume in the root partition, including alternate volume header and reserved tail room;
- if the root is absent or corrupt, it falls back to Android.

This is a good safety property: the menu never branches into a half-written iOS root.

However, key input, display, watchdog, UFS, memory map, ramoops, PMIC and reset behavior are all MediaTek/MT6781-specific. None of this is drop-in for SM7250/picasso.

## Qualcomm/Open Mapple status relevant to picasso

Open Mapple does have Qualcomm repositories:

- `xnu_kernel_qcom_common`
- `xnu_kernel_qcom_sm7150`
- `xnu_device_xiaomi_sweet` — Redmi Note 10 Pro, SM7150/Snapdragon 732G
- `xnu_device_google_sunfish` — Pixel 4a

But the manifest states explicitly: **qcom is build-only, not yet booted by anyone**. The `sweet` README repeats that nobody on the project owns the phone and the kernel has never been run by them.

`xnu_kernel_qcom_sm7150` is essentially empty; most Qualcomm code is currently in `xnu_kernel_qcom_common`.

The Qualcomm shim is a **single-boot XNU shim**, not a dual-boot chainloader:

- ABL starts the shim in place of Linux;
- payload is expected in the ABL initrd as `MAPPLEPL`;
- shim copies kernel segments, builds ADT/boot_args and jumps to XNU;
- no evidence of a finished Qualcomm split-boot menu or Linux return path comparable to `mtkloader`.

Picasso is SM7250/Snapdragon 765G, not SM7150/732G. They are generationally related but not the same platform. UFS, clocks, PMIC, display, touch, memory map, bootloader and peripheral details differ enough that Open Mapple qcom work is useful reference material, not a working base.

## Relationship to the existing picasso-linux boot chain

The existing `/home/tritm/orca/workspaces/picasso-linux` project already reports:

```text
boot-linux-auto.img: BootShim → Mu-Silicium → XnuLoader → Linux EFI stub
```

and uses artifacts such as `payload-linux.bin` and `boot-linux-auto.img`. That is important: picasso-linux may already have a more suitable Qualcomm boot/payload path than Open Mapple's qcom shim.

Therefore the best picasso design is probably not “port mtkloader”. It is:

1. understand the existing picasso-linux BootShim/Mu-Silicium/XnuLoader chain;
2. understand the existing UniXNU/picasso XNU chain;
3. build a minimal parent loader/menu that can select either payload;
4. preserve a stock/tested boot image and use RAM boot until every stage is proven;
5. only then consider writing a boot partition.

## What transfers directly to picasso

| SplitBoot concept | Transferable? | Notes |
|---|---:|---|
| GPT carve from end of userdata | Concept only | Dangerous; picasso Linux may already use `linux`/`denial`/`userdata` differently |
| Separate raw `xnusys` partition | Yes | Fits existing XNU raw-system-image model |
| Chainloader embedded before Linux kernel in boot.img | Yes | OS-agnostic mechanism; also used by hakios-begonia |
| Boot menu with safe fallback | Yes | Must be rewritten for picasso input/display/bootchain |
| HFS+/HFSX root integrity check before XNU | Yes | Very useful; prevents booting half-written root |
| Saved stock boot + hash-recorded chained boot | Yes | Critical for safe uninstall/recovery |
| Transactional installer with failure injection | Yes | Best part of the repo |
| MT6781 loader code | No | Platform-specific registers, memory map, PMIC, display, watchdog, UFS |
| Open Mapple qcom shim as complete solution | No | Single-boot and build-only; not a dual-boot implementation |
| 32 MiB boot-partition constant | No | Device-specific |

## Linux + iOS versus Android + iOS

Technically Android is Linux, but the user's likely meaning is mainline/custom Linux such as the existing picasso-linux installation. In that sense:

- `mapple_splitboot` does not care that the chained kernel is Android-specific; it only requires an ARM64 Linux kernel Image inside an Android boot image v2.
- A mainline Linux kernel can therefore be chained by the same packing technique if its correct DTB, cmdline, ramdisk/initramfs, load address and boot image metadata are used.
- The harder part is not chaining Linux. The harder part is writing the picasso-specific bare-metal selector that can initialize/read enough hardware to choose and launch either payload safely.

## Closest prior art: `hakios-begonia`

`criollojoel10/hakios-begonia` explicitly targets Arch Linux ARM + Phosh dual-booting with XNU on Redmi Note 8 Pro (`begonia`, MT6785).

Important ideas:

- Linux remains the daily/default OS;
- a small chainloader sits in front of the Linux kernel;
- a one-shot request asks for XNU;
- XNU runs, writes its log, then the device returns to Linux;
- logs/control state are in ramoops and/or a raw microSD partition;
- XNU system image lives outside the Linux root, initially on microSD;
- project status is still pre-hardware-proof despite built images.

This is conceptually closer to picasso's desired Linux+iOS setup than Open Mapple's Android-centric installer. It also shows a safer incremental path: first prove the control/log loop without XNU, then a tiny XNU hello payload, then a real root.

## Recommended picasso architecture

### Phase 0 — no writes, inventory only

1. Dump and preserve the exact GPT and boot image layout of picasso.
2. Record sector size, boot partition size, boot image header version, kernel compression/format, DTB source, initrd layout, load addresses and fastboot behavior.
3. Inventory existing partitions: `linux`, `denial`, `userdata`, `metadata`, `boot`, `init_boot`, any free space.
4. Document current picasso-linux boot chain and UniXNU boot chain side by side.

### Phase 1 — RAM-only chain proof

1. Build a chain image in RAM-boot form: selector stub + current Linux kernel/payload.
2. Selector must immediately chain Linux with no behavior change.
3. Add logging to a safe memory region or USB/fb console.
4. Prove repeated `fastboot boot` RAM tests only; no flashing.

### Phase 2 — one-shot XNU selection

1. Add a tiny XNU/hello payload rather than the full iOS root.
2. Use a one-shot request mechanism: file/flag in a raw partition, boot-args fragment, or a small persistent record.
3. Default must always return to Linux.
4. XNU failure/watchdog/panic must return or reset into Linux with logs preserved.

### Phase 3 — real iOS payload, still RAM-only

1. Use the existing UniXNU/picasso kernel and payload format if possible instead of Open Mapple's format.
2. Verify storage driver access to the intended XNU system partition.
3. Add root-image integrity checking before starting XNU.

### Phase 4 — persistent dual boot, only after explicit user approval

1. Design GPT changes on paper and dry-run them against dumped GPT images.
2. Write a picasso-specific transactional installer modeled on `split.c`.
3. Save stock Linux boot image and hash every chained image.
4. Implement uninstall before first real flash.
5. First flash only after repeated RAM-boot success and explicit user confirmation.

### Phase 5 — boot menu polish

1. Volume/power or timeout selection.
2. Last-boot default and one-shot selection.
3. Safe fallback if XNU root missing/corrupt.
4. Log capture available from Linux.

## Immediate risks specific to picasso

- **Data loss:** split-carve intentionally erases userdata/metadata. Picasso Linux may already use userdata or a Linux-specific partition. Never run the Open Mapple installer unmodified.
- **Wrong platform code:** MT6781 register constants and memory layout are invalid on SM7250.
- **Qualcomm bootchain differences:** picasso uses ABL/Android boot images; Open Mapple qcom support is unfinished and not boot-proven.
- **Boot partition size/payload size:** hardcoded X6826B 32 MiB limit is invalid for picasso until measured.
- **Storage:** XNU root access requires a working bare-metal or kernel-side storage path. Open Mapple's MTK UFS/eMMC/SD choices do not transfer directly.
- **Rollback:** flashing boot before an uninstaller exists risks losing the known-good Linux boot path.
- **iOS services:** dual boot does not change the separate iServices/activation/SEP/server-trust blockers documented in `docs/research/iservices-team/CONSOLIDATED-NOTES.md`.

## Bottom line

Use `mapple_splitboot` as a **design reference for safe dual-boot packaging and transactional installation**, not as code to flash.

For picasso, the most credible path is a hybrid:

- boot/payload mechanics from the existing picasso-linux and UniXNU projects;
- chainloop/control/logging ideas from `hakios-begonia`;
- installer safety model from `open-mapple/mapple_splitboot`;
- Qualcomm/hardware details from our own picasso work, with Open Mapple qcom only as reference because it is build-only and unbooted.

The first concrete next step should be a read-only inventory document comparing picasso's existing Linux boot chain, XNU boot chain, GPT layout and boot image format. No partition or boot-image write is justified yet.
