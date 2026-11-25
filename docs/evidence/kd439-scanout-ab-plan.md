# kd439: direct DPU scanout readiness and the A/B boot-argument plan

Date: 2026-11-25. Source baseline: `6c17f58` (the tree the v11/v12 kernels were
built from). This is a host-side review only. No image was built and the phone
was not touched. The v12 boot line contains credentials and is not repeated
here. Only the arguments each variant adds or changes are listed.

## 1. What the v12 kernel already contains

`drivers/NativeMobileDisplay/NativeLegacyDisplay.cpp` at `6c17f58` is
**byte-identical** to YinCQL `70f7455` ("display: bring back the zero-copy DPU
scanout the PR19 review removed"). It is also byte-identical to the file on
`silenzio111/stage12/picasso-ios16`, the branch the 120 Hz (`3b1bb85`) and
lock-screen (`8d345d5`) notes were measured on. The v12 kernel therefore
already contains the hardware-verified direct-scanout path (gpu68/gpu72:
`mapfails=0 fallbacks=0 latch_timeouts=0`, ~16.6 ms median period). It stays
off only because v12 never passes `sheng-dpu-scanout`. Without that argument
`startDirect()` returns at `NativeLegacyDisplay.cpp:1206`, and every frame takes
the GPU-offer path (`sheng-fb-gpu=1`) or the CPU-copy path.

### Scanout modes as implemented here

`startDirect()` (`NativeLegacyDisplay.cpp:1204-1225`) parses
`sheng-dpu-scanout` once at display start (`:1205`):

| Value | Effect |
| --- | --- |
| absent / `0` | No SMMU or SDE access. Frames go through the GPU offer (`:738`) or the CPU copy (mode 0, the v12 behaviour). |
| `1` | `dpuStart()` only. It takes over the display stream's apps-SMMU bank and installs the 1 GiB identity blocks and slot tables. No flips happen. The boot scanout at 0xa0000000 keeps working through the identity map. Frames are still copied. |
| `>=2` | Mode 1, plus fence interface check, slot page buffer, latch and fence timers, then `directOn` (`:1208-1224`). Each panel-sized surface is flipped through a 32 MiB SMMU window (`:678-707`). |

**There is no mode 3 in this tree, in `70f7455`, in YinCQL `main-ios16`, or
on `silenzio111/stage12`.** The only test is `mode<2` (`:1208`), so `=3`
behaves exactly like `=2`. The "direct (`=3`)" in silenzio's
`docs/experiment-20261113-ca-frame-rate-arbitration.md` was the value
booted on the nm-series. The kernel source that would give it a separate
meaning is not in the mirror. The `sheng-dpu-scanout` parse (`:1205`) is the
only consumer of the argument in this repo. NativeUfs, NativeAdreno and
`package/` do not read it.

### Completeness review of the mode-2 path (this tree)

| Concern | Status here | Where |
| --- | --- | --- |
| SMMU bank discovery | Finds the SMR that matches stream 0xb40. It requires S2CR type translate, CBAR S1_TRANS and SCTLR.M=0. Otherwise it stops with state `dead0001` and the copy path stays in use. | `:166-195` |
| SMMU register bounds | Checks that groups, banks and pages stay within the 0xd0000 mapping before it reads any context bank. | `:177` |
| Enable/undo | 66 contiguous pages (L1 + 64 L3). It writes TTBR0, TCR2, TCR and MAIR and verifies them, flushes the TLB and enables SCTLR. It then watches FSR for 50 ms. Any fault undoes every write (`dead0003`, `dead0004`, `dead0005`) and the boot scanout survives. | `:118-163` |
| Slots | 4 x 32 MiB windows at 0x10000000. The slot on screen and the slot waiting to latch are never remapped. Least-recently-used reuse. Each mapped surface is retained and `prepare()`d, so its pages stay wired while mapped. | `:101`, `:1133-1158` (`directSlot`) |
| Map validation | Rejects segment PA 0, PAs that are not page-aligned, and surfaces over 32 MiB before mapping. `dpuMap` returns 0 if TLB sync times out. | `:1146-1155`, `:196-209` |
| Fallback to copy on map failure | Yes: `++directFallbacks`, then `directToBoot()` points the pipe back at boot memory, and the GPU-offer or copy path handles the frame. Blank frames also return to boot memory first. | `:706-709`, `:638` |
| GPU fence | Waits until `retired >= submitted-at-swap` (`native_adreno_fences`, weak import `:47`, defined `NativeAdreno/NativeAdrenoPublish.cpp:1243`). Re-polls every 200 us on a timer, not by spinning. If the interface returns false (GPU not published), the frame is treated as written. That fits CPU-rendered surfaces. | `:1164-1173` |
| Latch | Polls CTL0 flush bit every 500 us. A 50 ms timeout is counted and then treated as latched. | `:1177-1195` |
| Early retire | The swap is retired when the flip is written, not after the latch. | `:697-700` |
| Teardown | `stop()`/`free()` call `stopDirect()` before the SDE mapping is released. It flips back to boot memory, releases slots, and removes the timers. | `:420-424`, `:1226-1235` |
| CDC snapshot | `native_legacy_direct_snapshot` copies the surface on screen into boot memory (`patches/picasso-cdc-snapshot-xnu.patch`). | `:1321` |
| Other apps-SMMU users | No bank conflict found. UFS bypass takes the last bank (`NativeUfs.cpp` `smmuBypassStream`). The USB console bind skips banks that already have S2CR users (`patches/picasso-usb-console-xnu.patch`, bind plan). WLAN uses fixed bank 4. The display measured bank 2. If another driver had already enabled bank 2, `dpuStart` refuses it (`sctlr&1`) and copying continues. | see files |

**Panic safety:** no `panic()` exists on the direct path. SMMU and SDE
registers are reached only through checked `IOMemoryMap`s (`:167-170`,
`sdeEnsureMapped` `:963-973`). All failure exits leave `directOn=false` and the
copy path in use. A display-master fault after enable (for example a remapped
slot read mid-scan) shows up as a DPU underrun or garbage on screen, not as a
CPU exception.

### Differences vs YinCQL `main-ios16` (`0313bad`)

`70f7455` is an ancestor of `main-ios16`. Four later commits touched the file
(`c22fe13`, `de5d79d`, `52bdbda`, `0313bad`). `diff` of
`main-ios16:NativeLegacyDisplay.cpp` against this tree:

| # | main-ios16 change | Effect on mode 2 | Port? |
| --- | --- | --- | --- |
| 1 | **Early retire removed** (`c22fe13`): "Never signal completion merely because the flip was queued". `transferred=true;latchNeedsFinish=true` always. | Swap is retired after the latch. Closes the window where the compositor can reuse the previous surface before the pipe has left it. Costs back the frame-rate gain wf341 measured from early retire (31-33 fps to 42-46 fps). | No. This is a frame-rate/tearing trade-off to measure on hardware, not a correctness fix. Kept as a risk (see §5). |
| 2 | **Latch timeout no longer completes** (`completeLatch` returns while the flush bit is set; `latchTick` only counts the first timeout, with `directLatchStalled`). | No remapping of a slot that may still be scanned. A pipe that never latches now freezes the display permanently. | No. It moves the failure from "possible one-frame garbage" to "frozen UI". `latch_timeouts=0` across 10k+ flips on hardware. An abort criterion covers it. |
| 3 | **Fence interface false means wait** (re-arm 500 us) instead of treating the frame as written. | With CPU-rendered surfaces or a GPU that never publishes, the direct path waits forever. The 1.5 s recovery cannot help because `gpuStartTick` is only set by the GPU-offer path. | No. It is worse for this tree's mixed CPU/Metal compositor. |
| 4 | `dpuMap` rejects `count==0`, `pages==NULL` and PA 0 before it touches any L3 entry. | Hardening only. `directSlot` already rejects PA 0 and misalignment, and a partial L3 rewrite only touches a slot that is not on screen. | Not needed. |
| 5 | 1.5 s stalled GPU-frame recovery in `kickOnce` removed (presenter timeout relied on instead). | GPU-offer path only, not direct scanout. | Not relevant to this task. |
| 6 | `sheng-vsync=60 sheng-vsync-fixed=1` also publishes refresh properties and fixed attributes. | 60 Hz lock only. | Not needed for B1/B2. |
| 7 | Null-VA checks on the SDE and SMMU probe maps. Probe bounds check `idr1` bit 31 / banks / pages. | `sheng-sde-probe=1` only. `dpuStart` already has the bounds check (`:177`). | Not needed (the probe is not enabled). |
| 8 | Bounded `PICASSO_DISPLAY surface sample=` geometry log. `frame_trace` clamp. | Diagnostics. | No. |

The comment `c22fe13` placed above the path ("Experimental direct scanout ...
Playback images disable direct scanout") records YinCQL's policy of leaving
it off pending buffer-lifetime qualification. It does not report a crash.

### Decision: no source change

Mode 2 is complete and hardware-proven in this exact source. The YinCQL
deltas are policy trade-offs (1-3) or redundant hardening (4, 7). None of them
is a "small, clearly-correct fix needed to make mode 2 usable". This task
therefore makes **no code change** and adds no host test. One minor
non-blocking observation: `directSnapshot()` writes boot memory without
clearing `copyShadowValid`. After a CDC snapshot followed by a fallback copy,
the differential copy can leave snapshot pixels in unchanged regions. That
needs a CDC snapshot plus a fallback in the same session, so it does not affect
this A/B. It is a one-line follow-up (`copyShadowValid=false;` at the end of
`directSnapshot`).

## 2. Boot arguments, and where each one is parsed

| Argument | Parsed at | Meaning |
| --- | --- | --- |
| `sheng-dpu-scanout=<n>` | `NativeLegacyDisplay.cpp:1205` | See the mode table above. Needs `primary` (GOP handoff, `offline-legacy-gop=1`, `:1251`) and the MDP map. |
| `sheng-vsync=<Hz>` | `:364` (software tick, 1..240), `:540-541` (`IOMFBDisplayRefresh` published only if >60), `:552-553` (`getRefreshAttributes` override only if >60) | v12 carries `sheng-vsync=60` (board default, `board.toml:299`). |
| `sheng-vsync-fixed=1` | `:554`, applied `:558` | Maximum interval = minimum (one fixed rate). Only takes effect when `sheng-vsync` > 60. |
| SMMU / bank arguments | none | The bank is discovered from the live SMR/S2CR (`:179-188`). No argument selects it. The window and slot count are compile-time constants (`:101`). |
| `sheng-early-retire` | `:721`, `:734` | Affects only `sheng-sde-flip` / `sheng-sde-selftest`, **not** the DPU path. Do not add it. |

`native_legacy_set_refresh_properties` (used for `sheng-vsync` > 60) is a fixed
kernelcache address. `scripts/build-picasso-display.py:97,114` checks the
original bytes there at build time, so a wrong kernel fails the build rather
than panicking.

Prerequisites already present in v12 (unchanged): `offline-legacy-gop=1`,
`offline-legacy-transfer=1`, `offline-legacy-register=1` and the NativeAdreno
GPU (for `native_adreno_fences`). `sheng-fb-gpu=1` can stay. The direct path
runs before the GPU offer (`:678` precedes `:738`) and only gives frames to it
on fallback.

### 1000-byte boot-line budget

DarwinBoot holds at most 1000 bytes. `scripts/check-picasso-target.py:26-28`
rejects a longer `board.toml` line. History: gpu11 at 999 bytes
(`docs/ios16-migration-status.md:162`), and the stage12 validation at 995 bytes
after dropping `picasso-wled=1` (`docs/ios16-hardware-boot-20261106.md:241-244`).
The current `board.toml` defaults already join to **995 bytes**. The v12 line
is a separate private configuration. Measure its length privately with
`len(' '.join(args).encode())` before building each variant.

| Change | Bytes added (with separating space) |
| --- | --- |
| `+sheng-dpu-scanout=2` (or `=3`) | +20 |
| `sheng-vsync=60` to `sheng-vsync=120` | +1 |
| `+sheng-vsync-fixed=1` | +20 |

If a variant goes over 1000, free space the way `scripts/build-wf-payload.py:58-61`
does. With physical touch, drop the synthetic-swipe trio
`offline-hid-swipe-delay=8 offline-hid-auto-home-count=8 offline-hid-swipe=8`
(76 bytes). Drop the same arguments from the control so that only one variable
changes. Never truncate the line silently.

## 3. A/B variants

All variants: same v12 kernel, seed, trust cache, ADT and addon. Only the
boot-line deltas below change. `fastboot boot` only.

| Variant | Delta vs v12 line | Purpose |
| --- | --- | --- |
| **A (control)** | none (v12 unchanged; if budget trimming was needed for B, apply the same trim here) | Mode 0: GPU offer / CPU copy |
| *A1 (optional pre-step)* | `+sheng-dpu-scanout=1` | Proves the SMMU takeover alone on this build (no flips). Run it if B1's first boot is to be de-risked. |
| **B1** | `+sheng-dpu-scanout=2` | Zero-copy direct scanout at v12's 60 Hz attributes |
| **B2** | `+sheng-dpu-scanout=3` | **Not a distinct variant here:** `=3` runs the same code as `=2` (`:1208`). Booting it only repeats B1. Recommended replacement, **B2'**: `+sheng-dpu-scanout=2`, `sheng-vsync=60`→`sheng-vsync=120`, `+sheng-vsync-fixed=1` (the `3b1bb85` 120 Hz attributes, which measured median 22.0 ms vs 25.2 ms with direct scanout on). |

Run B2' only after B1 passes. It changes two things (scanout and refresh
attributes) relative to A, but only the refresh attributes relative to B1.

## 4. Log markers that confirm the mode

Kernel `printf`/`IOLog` lines on the CDC console:

| Marker | Source | Expected |
| --- | --- | --- |
| `PICASSO_DPU smmu scr0=… groups=81 banks=62 pages=128` | `NativeLegacyDisplay.cpp:175` | A1/B1/B2'. Absent in A. |
| `PICASSO_DPU stream smr=84020b40 s2cr=2 bank=2 cbar=… sctlr=…` | `:189` | bank 2, sctlr bit 0 clear |
| `PICASSO_DPU smmu state=80000002` | `:193` | `8000000<bank>` = enabled. `dead000N` = refused or undone (copy continues). |
| `PICASSO_DPU direct scanout on bank=2 window=10000000 boot=a0000000 stride=4320` | `:1223` | B1/B2' only: direct path armed |
| `PICASSO_DPU no fence interface` / `PICASSO_DPU start failed …` / `PICASSO_DPU smmu not ready state=…` | `:1209`, `:1219`, `:1207` | Must not appear. If one does, the mode is not active. |
| `PICASSO_DISPLAY frame N kind=3 …` | flip `:696` → `package/PicassoDisplay.cpp:164` | B1/B2': direct frames are kind 3. A shows kind 0/1. Printed for the first 200 frames, then every 64th. |
| `PICASSO_DPU_FRAME n=… period_us=… fence_us=… latch_us=…` | `:1237` (every 30 flips, `:701`) | Frame period. The lag metric for A vs B. |
| `PICASSO_DPU flips=… maps=… mapfails=0 fallbacks=0 latch_timeouts=0 …` | `:1245` (every 120 flips, `:702`, at most 200 prints) | Health counters |
| `PICASSO_DISPLAY copy sample=…` | `package/PicassoDisplay.cpp:148` | A: keeps growing. B: should stop growing once the direct path engages (fallbacks only). |
| `PICASSO_DISPLAY event=11 sample=… a=5 b=78` | `getRefreshAttributes` `:559` → `PicassoDisplay.cpp:73,151` | B2' only: 0x78 = 120 Hz attributes reported. `a=4 b=78` = 120 Hz tick started (`:372`). |

The on-screen banner counters (`BootProgress.c`, `SWAP … er=`) are hidden
because v12 boots with `sheng-banner=0`. Rely on the console lines.

## 5. Abort criteria (revert to A immediately)

1. Any `PICASSO_DPU smmu state=dead000N`, `start failed`, `no fence
   interface` or `smmu not ready` line. The mode is not active, so the run is
   not a B measurement. Record it and stop the variant.
2. Kernel panic, watchdog reset or loss of the CDC console after
   `direct scanout on`.
3. `latch_timeouts` > 0, or `mapfails`/`fallbacks` growing steadily (more
   than a handful per 120 flips).
4. Frozen UI with `flips=` not advancing while touch input is delivered
   (`PICASSO_DPU_FRAME` stops for more than 5 s during interaction).
5. Visible tearing, stale tiles or garbled stripes. Early retire (§1 #1) can
   let the compositor reuse the buffer still being scanned. CPU-cached writes
   to an IOSurface are not cleaned before the DPU reads it: L3 entries use MAIR
   index 0 = 0x44, Normal non-cacheable (`:140`, `:199`). Either can show up
   with the Metal client mix v12 has (`opens=4`), which the earlier proofs did
   not run.
6. Battery temperature rising above the A control under the same workload
   (v12 already showed 41.3-41.7 C and `busy=99`).

## 6. CADisplayLink range hook (`nm_dl_range_hook` / `rangeFIX`)

**Not in this repo.** No source here contains `nm_dl_range_hook`, `rangeFIX`,
`native_metal`, or any `CADisplayLink` / `setPreferredFrameRateRange:` hook.
The mirror does not contain it either. Only silenzio's note
(`8d345d5`, `stage12`) describes it. The fix lives in silenzio's private
`native_metal/src/frontend/nm_metal_plugin.mm`.

This repo's Metal plugin is a different code base. `NativeAdrenoMetal.bundle`
is built from the pinned UniXNU core tree (`upstream.rev`), Mesa Turnip and
metal2vulkan, by `build-adreno-metal-plugin.py`, on macOS
(`handoff/gpu-metal-plugin-handoff-2026-11-23.md` §3-4,
`handoff/metal-plugin/README.md`). Its source is not vendored here.

Porting `rangeFIX` needs:

- **Where:** the SpringBoard inject library
  `package/picasso-springboard/` (built by `scripts/build-picasso-sb-inject.py`,
  loaded with `picasso_inject_sb`). It is already SpringBoard-scoped and
  already swizzles ObjC methods with signature checks
  (`picasso-input-cache.m` `class_replaceMethod` pattern). That is a better
  home than the Metal plugin, which also loads into backboardd.
- **What:** replace `-[CADisplayLink setPreferredFrameRateRange:]`
  (`CAFrameRateRange` = three `float`s: minimum, maximum, preferred). Before
  calling the original, raise `preferred` in (0, 60) to 60 and `maximum` < 60
  to 60, and log once with a `rangeFIX` marker. Check the method's type
  encoding before installing, as the existing hooks do.
- **Cost:** macOS rebuild of the dylib, a new CDHash in the owner trust module
  (`scripts/picasso_ui_trust.py`, `owned_trust_library` in `board.toml`), and a
  new Data/addon payload. That is a userland change, separate from this
  kernel boot-argument A/B, and should be its own variant (C), not mixed into
  B1/B2'.
- **Caveat (from `8d345d5`):** arbitration is display-global. A non-SpringBoard
  process asking for a low rate can still throttle the server display link.
  The lock-screen 10 Hz is independent of scanout mode (it was seen with both
  `=0` and `=3`), so B1/B2' are not expected to fix it.
