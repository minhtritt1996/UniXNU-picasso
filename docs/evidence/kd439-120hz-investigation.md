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
