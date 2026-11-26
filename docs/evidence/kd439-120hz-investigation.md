# 120 Hz investigation — evidence chain (2026-11-26)

## Established facts
1. Panel hardware really scans at ~120 Hz: 224 direct-scanout latch samples, max 8.79 ms (a 60 Hz panel would show latch times up to ~16.7 ms).
2. GPU is not the bottleneck: busy ~5% at 625 MHz during activity; upstream Adreno740 perf commits (5eb625f publishMapped skip, fb190cb fence-wake) already ported — no GPU-side wins left.
3. Steady-state production can hit cadence: frame periods 6.7-8.4 ms during continuous scrolls.
4. All stalls have fence_us=0 — GPU already done; stalls are pre-submit/frame-production stalls.
5. vsync is a SOFTWARE timer on the same display workloop as flip/latch work — any long workloop item delays vsync and therefore the compositor.

## Refuted hypothesis
H1 (interaction hitches caused by CPU frequency ramping): REFUTED by W17's A/B measurement. The boost fix (80b5ffd, boost all domains on touch) works at cpufreq level (d0 jumps 450→1101 MHz on input) but first-frame latency after idle-touch did NOT improve (10-22 ms in both baseline and boost).

## Prime suspect chain (unfixed)
Every large stall (0.2-1.6 s) is bracketed by a storm of:
  PICASSO_SURF name=backboardd selector=6 sin=0 sout=0 in=32 out=2664 ret=e00002c2
- e00002c2 = kIOReturnBadArgument.
- selector 6 = the compositor's wait-for-present call (see NativeLegacyDisplay.cpp ~line 465 comment).
- The wait's 32-byte input struct is rejected at argument validation — prime suspect: iOS16 ABI shape mismatch (PICASSO_IOS16_ABI shim region in unixnu-source-kernel.patch ~line 6215-6245).
- backboardd retries in a hot loop forever → CPU burn (cpufreq busy 86-99% during long stalls) + frame production freeze.
- This ONE mechanism explains both hitch classes and why CPU boost cannot help.
- Check whether announcePoweredByFirmware() is actually called in the current boot path, and what the correct 32-byte input shape is.

## Secondary facts
- tx_flush/disk5 I/O errors appear in BOTH pristine and edited payloads — environmental/volume-state, not caused by payload editing.
- CDC console commands can be corrupted by interleaved kernel prints — measurement harness must verify acceptance per command and retry (W17's measure/ harness implements this: tty auto-detect, ACK/retry, screenshot-verified unlock).
- W16's 41ff789: always-on vsync lateness counters + display event 11 per-subtype late_us + aggregated disabled in offline launch policy + scripts/picasso-stall-hunt.py.

## ABI shim decode (root cause anatomy)
- iOS16 LOCK struct = 0xa68 = **2664 bytes — exactly the out=2664 in every failing call**.
- iPadOS17 LOCK struct = 0xc68 = 3176 bytes. The kernel driver is 17-ABI; backboardd is 16-ABI.
- The shim (picasso_ios16_lock/picasso_ios16_limits in unixnu-source-kernel.patch ~line 6065-6125) exists to narrow 17-ABI output into the 16-ABI struct, and picasso_surface_lock_selector() explicitly includes selector 6 among intercepted selectors (0/2/4/6/7/34).
- Failure anatomy: validation rejects the call with kIOReturnBadArgument BEFORE the shim narrowing can run — either the output-size validation expects 0xc68 and refuses the 0xa68 buffer, or the hook does not trigger on this path. The fix must let the iOS16-sized call through the validation gate so the shim can do its narrowing job.

## W18 instrumented measurement (kernel 41ff789) — pivotal findings
1. Runtime frame production ran at ~78 Hz effective (every event-11 line had hz=78) although sheng-vsync boot-arg is ABSENT and the driver default is 120 Hz — contradiction unresolved. If production targets 78 Hz, nothing else can deliver 120. Meanwhile older evidence contradicts a 78 Hz scanout: sustained 6.7-8.4 ms frame periods in continuous scrolling and hardware latch times never exceeding 8.8 ms (78 Hz implies 12.8 ms quantization). Hypotheses: (a) vsyncHz variable carries measured/effective cadence rather than configured rate; (b) display-published timing/refresh properties say 78 and the compositor targets that regardless of the 120 Hz timer — check native_legacy_set_refresh_properties and what rate the published timings carry.
2. H2 (vsync workloop blocked) REFUTED for long stalls: vsync_lastlate_us small (96-981 us) at stall points; stalls are not delayed-vsync artifacts.
3. Class-B hog identified with hard numbers: dasd pid 63 = 5480 ms CPU in one inter-sample window, CalendarWidgetExtension pid 236 = 2642 ms in the same window. aggregated still ran (seed patch panicked) with smaller bursts.
4. selector-6 corrected: it is IOSurfaceRootUserClient fast-create/lock (not the present-wait). 188 identical kIOReturnBadArgument failures in one measurement run — per-frame cost, compositor presumably falls back to a slower create path. The iOS16->iPadOS17 expansion shim exists but the call fails before it can succeed.

## Scanout timing architecture finding
No code anywhere in this port programs panel/DSI/SDE scanout timing — the display pipeline is purely GOP-inherited. The scanout rate is whatever the bootloader (ABL/UEFI) configured before handoff. Therefore: (1) if the bootloader configures 60 or 78 Hz, the panel scans at that rate regardless of anything userspace/the kernel does; (2) achieving 120 Hz scanout requires programming the SDE/DSI panel timing in-kernel (the SDE register base 0xae00000 is known, sdeProbe reads it with sheng-sde-probe=1 — never enabled in any shipping image so far); (3) all prior software-side evidence (frame periods, latch times) is consistent with this because production is not backpressured by scanout. Reading the SDE timing registers is the only reliable way to know the true scanout rate.

## SDE timing decode (from W18 probe + downstream register semantics)
Probe of INTF1 (base 0x6b800): TIMING_ENGINE_EN=1, HSYNC_CTL=0x19a0004 (hsync_period=410 clocks, pulse 4), VSYNC_PERIOD_F0=0xf70a8=1015976 pixel clocks/frame -> vsync_period=2478 lines exactly, VSYNC_PULSE_WIDTH_F0=0x668=1640 -> vsync pulse=4 lines exactly. Vertical geometry: vtotal 2478 = 2400 active + 78 porch lines. Horizontal: 410 clocks/line for a 1080-wide panel implies ~3 px/clock packing (410x3=1230=1080+150 porch). KEY INSIGHT: Xiaomi DFPS panels stretch v_front_porch to lower refresh at fixed pixel clock; 78 lines of porch is SMALL — if the pixel clock is the panel's native 120 Hz-mode clock, the scanout is already running at ~115-120 Hz, and the b=78 readings in event 11 would be a telemetry misinterpretation. Definitive measurement: INTF_FRAME_COUNT at INTF+0xAC (enable via INTF_FRAME_LINE_COUNT_EN at +0xA8 write 0x3), read twice N seconds apart. Reference panel timings: downstream kernel repo august-aosp/android_kernel_xiaomi_picasso.

## RESOLVED: the "78 Hz" mystery was a hex/decimal misread
PICASSO_DISPLAY event=11 lines print all fields with %llx (hex). The observed b=78 is 0x78 = 120 decimal — the pipeline was ALWAYS correctly configured at 120 Hz (sheng-vsync default, no override in any image). Cross-check: c=7e4 in the same lines = 0x7e4 = 2020 us, matching W18's reported max lateness. The vsync event fields are: a=vsync sub-event type (0 armed, 1 sent, 2 idle, 3 late, 4 started, 5 refresh-properties), b=hz in hex, c=late_us in hex. Consequently: no panel reprogramming is needed for the rate question; the remaining real work is (1) IOSurface fast-create input adaptation, (2) dasd/aggregated hog mitigation. Frame-counter confirmation of hardware scanout remains worthwhile but is no longer blocking.

## IOSurfaceRootUserClient dispatch table (extracted from kernel-in-payload.macho)
Entries are 40 bytes at stride 0x28, layout: fn ptr (8), scalarInputCount, structureInputSize, scalarOutputCount, structureOutputSize, padding. Key entries: sel0 structIn=any structOut=0xc68; sel2 structIn=0xc structOut=0xc68; sel4 structIn=0 structOut=0xc68; sel6 structIn=0x20 structOut=0xc68; sel7 structIn=0 structOut=0xc68; sel13 structOut=0x28 (limits); sel34 structOut=0xc68. CONCLUSIONS: (1) the input size 32=0x20 that backboardd sends for sel6 EXACTLY matches the kernel expectation — input adaptation is NOT needed, that hypothesis is dead; (2) the failure is purely output-size validation: table demands 0xc68, caller offers 0xa68, xnu rejects undersized output before the method body; (3) since PICASSO_SURF failure lines print, the hook executes — so the expansion preconditions must be failing (structureOutput NULL or structureOutputDescriptor set), or validation uses pre-hook captured sizes. The decisive instrumentation: log structureOutput/structureOutputDescriptor nullness in the failure path.

## Latch-timing corroboration of 120 Hz scanout
The direct-scanout latch mechanism (NativeLegacyDisplay completeLatch/latchTick) polls SDE register bit at 0x2000+0x18 until the hardware finishes committing the new scanout address — inherently bounded by the scanout vsync period. latch_us therefore measures scanout pickup latency, not copy bandwidth. Observed latch values max ~8.8ms (never higher across all measurement history) corroborate ~120 Hz scanout: at 78 Hz (12.8ms period) latches would sometimes reach ~12.8ms, at 60 Hz up to ~16.6ms — never seen. Combined with the hex-decode resolution (b=0x78=120), scanout rate should be treated as confirmed 120 Hz unless the frame counter says otherwise. Note: 500us polling granularity adds minor quantization but the latch is bookkeeping-only (early retire already unblocks the compositor), so it does not gate frame production.

## Endgame integration checklist (prepared ahead of worker report)
1. Cherry-pick/merge worker fixes onto main; verify no conflicts in drivers/NativeMobileDisplay and patches/unixnu-source-kernel.patch
2. Export any build-tree kernel edits through the proper patch export path (W18's fastcreate instrumentation currently lives only in its build tree — must be exported before integration)
3. Build release image in the worker tree (warm object cache) or fresh main checkout; verify kernel embedded in boot.img actually carries the fixes (check build date/strings in the mach-o, the W17 stale-image trap)
4. Validation measurement protocol: boot, verify unlock by screenshot BEFORE driving, verify each CDC command acceptance, no screenshots during timing capture, auto-detect ttyACM port, kill stale serial holders first
5. Pass criteria: no PICASSO_SURF BadArgument failures; no >100ms flip gaps during steady interaction after boot settles; dasd/aggregated absent or negligible in ps samples; frame period median ~8.3ms during continuous scroll
6. Hog permanence: launchctl disable proves causality but is runtime-only; the release needs either a fresh data seed (offline_disabled_jobs now includes com.apple.aggregated in board.toml) or a payload-side policy db patch
7. Hand to user for real-world confirmation with fastboot boot (never flash)

## 2026-11-26 — ROOT CAUSE OF LONG STALLS IDENTIFIED: GPU completion interrupt never wired

### The evidence chain (W18b data + mainline static analysis)

1. **W18b final hardware proof of scanout**: INTF frame counter measured 120 frames in 1.001s = 119.877 Hz on two boots. Scanout question closed forever: panel scans at 120 Hz.
2. **Hog hypothesis disproved as root cause**: hog-free measurement (jobs2) was WORSE — 679 stall lines, median frame 96.7ms, worst 517ms. dasd/aggregated/CalendarWidget are real but minor; they are not the main stall source.
3. **GPU health established**: dcvs telemetry shows ack_mhz=625 (near-max clock), cp_cycles_per_us=625, busy_permille=16-21 (GPU 98% idle). Neither frequency nor compute is the problem.
4. **The anomaly**: ~42% of GPU jobs exceed 8ms wall time (median 33-100ms) for tiny 16KB command buffers that the CP executes in microseconds. The pipeline is WAITING, not computing.
5. **Structural cause found in source**: `native_adreno_gpu_interrupt()` (NativeAdrenoPublish.cpp) — the designed completion-interrupt entry point — is never called anywhere in drivers/ or patches/. The picasso board never registers the kgsl IRQ. Therefore `g.interrupts` never becomes true, and the fence-wait path never activates its wake-by-interrupt branch (`wake = timeout_us && g.interrupts && ...` always false).
6. **Consequences**: (a) fence waiters cannot sleep-until-interrupt; with `clock.idle=nullptr` (Adreno620Cp.cpp) each wait ioctl returns after a single poll, forcing userspace retry loops with uncontrolled backoff; (b) retirement is only swept on the next submission or at the hangcheck pass, whose period is ~500ms (`second = polls/2` ⇒ 2 Hz) — exactly the uniform ~505ms stall quantization measured in jobs2 (worst_ms=[517,505,505,505,505...]).
7. **Bistability explained**: dense submission flow self-sweeps retirements and sustains good cadence (the mysterious good runs with 8.5ms median); any pause degrades the pipeline to the 500ms timescale. Run-to-run variance was never kernel differences — it is two equilibria of the same feedback loop. All earlier A/B confounds (boost validation, padding experiments) must be re-evaluated after this fix.

### The fix plan (dispatched to worker as W18c)

- Step 1 (cheap validation): shorten the hangcheck/periodic-pass cadence from ~500ms to ~2ms; if theory correct, long stalls collapse even before the interrupt work.
- Step 2 (real fix): register IOInterruptEventSource for the kgsl-3d0 IRQ in the picasso board bring-up (pattern in drivers/ArmCpu/ArmCpu.cpp); handler reads+clears RBBM_INT_0_STATUS and calls native_adreno_gpu_interrupt(status); enable CP_CACHE_FLUSH_TS (bit 20) and CP_SW (bit 8) in the RBBM interrupt mask at init, per downstream msm a6xx reference.
- Step 3 (methodology): because of bistability, every measurement now requires ≥3 separate windows per boot reported individually, never averaged.
- Validation counters: native_adreno_fence_wake[0]/[1] must count interrupts; waiters woken via [3] not [6]; jobtime distribution collapses below 8ms; frame cadence ~8.3ms sustained across windows.

### Status of other threads
- fastcreate selector-6: diagnosed (input ABI understood, output expansion correct in design) but padding experiments were confounded by the fence-latency bistability; re-evaluate after the interrupt fix.
- Hog permanence: still needed for final release quality (launchctl absent in rootfs; offline policy/seed regeneration path), but no longer blocking the 120 Hz goal.
- Minor: cosmetic diff-artifact `+` at NativeAdrenoDvfs.h line 48 — compiles correctly by accident (unary plus), clean up when touching the file.

## 2026-11-26 late — GPU INTERRUPT WIRED AND VALIDATED (W19)

Step 1 validated the theory cheaply: 2ms hangcheck kernel collapsed GPU jobs over 8ms from ~42% to 9/1474 (max 13.5ms), stalls dropped 679→8, and the uniform 505ms quantization disappeared.

Step 2 wired the real interrupt: stock kgsl_3d0 SPI 0x12c (GIC INTID 332, level-high) attached via armcpu_spi_attach after service publication; handler acknowledges RBBM_INT_0_STATUS via RBBM_INT_CLEAR_CMD; mask 0x03d0e242→0x03d0e342 adds CP_SW bit 8.

Validation on hardware (kernel ea3d0781...):
- irq=2956, fenceirq=2956 — exactly one interrupt per fence
- interrupt-driven wakeups replace periodic: wake_irq=91, wake_periodic=0
- GPU jobs over 8ms: 1/2957 (was ~42%)
- settings continuous scrolling: median 8025us, 14/15 under 9ms — true 120Hz cadence
- fastcreate failures in this run: 0 (to be confirmed across boots — possibly a pipeline-timing symptom)
- overall frame median 8587us vs 96728us in the bad equilibrium

Integrated into main: Adreno620Cp.cpp, NativeAdrenoPublish.cpp, NativeLegacyDisplay.cpp (frame counter probe). Validated boot.img preserved at release/boot-w19-gpuirq.img.

Residual classes under investigation (W19b): idle-touch phase gaps (33-50ms, fence_us clean — pacing or input latency), transition stalls (one 1105ms), repeated-run stability across fresh boots.

## 2026-11-26 later — W21: residual hitches localized; fastcreate is the dominant remaining blocker

Interrupt stability confirmed across 3 fresh boots: irq/fenceirq track jobs ~1:1, max job 10.9ms, over8 jobs 2-3 per boot. The GPU completion infrastructure is done.

But good equilibrium is NOT guaranteed even with interrupts working — idle-touch gaps of 1.5-1.9 SECONDS persist in bad boots while fence/scanout/vsync are all clean. The remaining bistability lives in the compositor's frame production, not in GPU completion.

Key measurements:
- Input-contact-to-scanout latency is bimodal: leftward probes 46-60ms, rightward 190-199ms. At those flips fence retirement is 0-1us, latch 2.8-8.4ms, vsync lateness <1ms — so latency is compositor-side production, direction/content dependent.
- fastcreate selector-6 failures are bursty (3/5/58 per boot) and STRONGLY correlated with stalls: 42 failures inside one second of a long no-flip gap in run3. PICASSO_UCPROF hit 83.2ms cumulative in selector 6 across 518 calls (~160us/call in-kernel) excluding userspace fallback cost.
- All sampled failing addresses end in 040 — page-UNALIGNED. Hypothesis: iPadOS17 IOSurface validation requires page-aligned backing, iOS16 tolerated unaligned.
- Zeroing the address eliminates failures but corrupts rendering (compositor writes into its own backing). Correct fix direction: offset-aware expansion (round address down to page, extend span by delta, same physical pages) — or kernel-copy wrapper as fallback.
- Process warning: a previous zero-patch never reached the booted kernel due to silent nested-patch regeneration. Runtime verification printf is now mandatory before measuring any kernel change.

Harness confound noted: synthetic 280ms swipes complete in ~1.3s (input injection pacing bottleneck in the worker/thread-call design, not submitReport itself at 85-201us). First-contact measurements remain valid.

Mission dispatched (W22): probe validation rules empirically (passing vs failing input words), implement offset-aware expansion, validate with inputflip harness, integrate through correct patch flow.

## 2026-11-26 final stretch — fastcreate root cause repaired (W22), both fixes integrated

Root cause of selector-6 failures found in the IOSurface binary itself: iPadOS17 client-memory validation forms the END of the validated span from the UNALIGNED input address plus the already rounded span — over-validating by the leading page offset. Sporadic rejection happens when the inflated end crosses a VM region boundary. Not an input-shape problem at all.

Fix: four-byte candidate-only prelink adaptation in scripts/prelink-picasso.py — end calculation now uses the aligned base (add x2,x9,x1 instead of add x2,x9,x8). Fully audited with reproducibility checks, one instruction scope, original kernelcache never mutated.

Hardware validation (kernel be929e96, boot.img 3eedb645):
- 158/158 selector-6 probes ret=0, zero e00002c2 failures
- 31 unaligned fast-create addresses all pass, including the exact historically failing shapes
- rendered content normal, no black surfaces, no wrapping
- rejected path documented: input-mutation retry modes; plain zeroing corrupts (compositor owns backing writes)

Integrated into main. Validated release image: release/boot-w22-final.img (sha256 3eedb645...) — contains BOTH the GPU interrupt fix and the fastcreate repair.

Residual under investigation (W23): no-flip gaps up to 1.8s and inputflip latencies up to 518ms persist, but measurement-validity caveat — gaps during legitimately static content are not user-visible hitches; synthetic input pauses mid-gesture confound the stall count. Attribution phase: IO/APFS blockage vs CPU scheduling vs allocation stalls, correlated against active-motion windows only.

## 2026-11-26 — W23 attribution: most remaining "stalls" are measurement artifacts

Decisive re-examination of the w22 run: ZERO of the six >200ms DPU_STALL gaps had actively moving touch — they are static-screen/injection-idle artifacts. fastcreate validated clean across 3 fresh boots (158-159/159 probes pass each time, zero failures, screenshots normal).

Real residual: first-frame/compositor-start latency 0.2-1.0s after input, including ~300ms with the finger demonstrably moving. Negative evidence comprehensive: not GPU/fences (0-2us), not fastcreate, not cpufreq, not CPU starvation, not surface allocation. The delay is BEFORE framebuffer submission entirely.

Key hypothesis under test (W24): harness artifact via input injection pacing. Synthetic swipes inject one report per ~72ms (5x slower than real) — apparent finger velocity too low to trigger immediate interactive-tracking gesture recognition; slow ambiguous gestures legitimately defer compositing until they resolve, matching the exact observed pattern "no production while moving, production after lift". Mission: pace injected reports at realistic ~15ms inside the kernel, re-measure. If latency collapses, the product is done; if not, measure backboardd compositor-thread wait channels.

## 2026-11-26/27 — W24: input-pacing harness fixed; residual latency is REAL

Decisive negative result: kernel-side input pacing now delivers ~17ms/report (realistic velocity, was ~72ms), yet the first-frame latency distribution is statistically unchanged (619/76.6/397/50.4/186.8/54.5 ms vs unpatched 547.9/78.6/396.7/44.5/184.8/55.6 ms). The 300ms+ active-motion no-frame behavior is REAL compositor/input-pipeline latency, not a measurement artifact. The distribution is bimodal: ~50-76ms vs ~186-619ms.

Also validated in passing: Darwin-archive wifi repair flow works (llvm-ar --format=darwin is mandatory — GNU ar archives are silently ignored by Apple ld64, causing undefined-symbol link failures); canonical docker build path restored and documented in repo AGENTS.md.

W25 dispatched: (1) cold-vs-warm repetition test — if repeated gestures to same content collapse toward 50ms, latency is content cold-start (decode/rasterize/surface warm-up) not structural pipeline stall; (2) backboardd thread-state attribution during the latency window.

## 2026-11-27 — W25 final attribution: cold-start upstream content work — investigation closed

Decisive experiments:
- Warm/cold collapse: rightward repetitions 619→397→186.8ms (70% collapse by 3rd repetition); leftward low from the start (76.6/50.4/54.5ms). Warm controlled repetitions uniformly low.
- Thread attribution: backboardd has ZERO runnable threads during cold misses (109/118 samples TH_WAIT) — it waits upstream, not blocked on IO/GPU/locks, not CPU-starved. SpringBoard threads are TH_RUN during the same window — actively producing.
- CONCLUSION: residual first-frame latency is cold-start content/scene preparation inside SpringBoard (decode/rasterize for incoming page), not a frame-pipeline defect. It diminishes with warm usage which dominates real-world experience. Direction asymmetry = content-dependent cost. Fix direction would be userspace pre-caching, not pipeline surgery — diminishing returns for a port.

FINAL STATE OF THE 120Hz GOAL: scanout 120Hz hardware-proven; frame pipeline sustained at true 120Hz cadence; GPU interrupt and fastcreate fixes validated across multiple boots; residual latency is content-preparation cost intrinsic to the OS, improving with use. Release image release/boot-w22-final.img.

## 2026-11-27 — CONSOLIDATION — 120Hz investigation closed, branch unified

Final state: all validated work consolidated into kd439-bringup-ab. Release image release/boot-w22-final.img (sha256 3eedb645...) booted and verified to home screen. Device rests running it.

Fixes in mainline: (1) GPU completion interrupt wiring — Adreno620Cp.cpp + NativeAdrenoPublish.cpp; (2) IOSurface fastcreate 4-byte prelink repair — scripts/prelink-picasso.py; (3) INTF frame counter probe; (4) input pacing + INPUTFLIP instrumentation (W24/W25).

Residual accepted: cold-start content preparation latency (SpringBoard decode/rasterize), collapses ~70% by 3rd repetition — intrinsic OS cost, not a pipeline defect.

Next workstream: audio + Bluetooth bringup.
