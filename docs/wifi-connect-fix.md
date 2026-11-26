# Wi-Fi connect fix — picasso, iOS 16.7.16 (W7)

Scope: association / 4-way handshake / DHCP / wifid on the Raphael-ath10k
(`wifi-ath10k/wifi/lx`) stack, boot-arg join (`wifissid=`/`wpass=`) kept.

Hardware logs analysed: `/tmp/kd439-wifi-logs/{ok-ssh,deauth,r18-deauth,r19-dhcp-fail}.log`.
No SSID/password/MAC is reproduced here.

## What the logs actually show

| log | JOINED | deauth | DHCP OFFER | result |
|-----|--------|--------|------------|--------|
| ok-ssh | yes | none | none | SSH up (configd `SIOCSIFADDR`) |
| deauth | yes | reason 2 + disassoc 1 | none | link down, no retry |
| r18-deauth | yes | reason 2 | none | link down |
| r19-dhcp-fail | yes | none | none | DHCP give-up after 12 |

Facts that fall out of the diff:

* The WPA handshake is **identical and clean in every log** — msg1→msg4,
  "THE KEYS ARE GIVEN TO THE DRIVER … THE NETWORK IS JOINED". GTK installs as
  index 1 / 16-byte CCMP; r19 even shows a later GTK rekey answered correctly.
  The handshake is not the problem.
* **No DHCP OFFER ever arrives in any log, including the working ok-ssh boot.**
  ok-ssh got its address from `configd` via `SIOCSIFADDR on en0
  (hand_to_stack=1)`, not from the in-kernel DHCP client — the kernel client
  gives up after 12 DISCOVERs in every log.
* The deauth is **intermittent and AP-initiated**, not deterministic: ok-ssh and
  r19 stayed associated; deauth/r18 got "DEAUTHENTICATES US, reason 2" then
  "DISASSOCIATES US, reason 1" a few seconds after join, with ~100 inbound
  multicast frames and 2–3 outbound broadcast DHCP frames in between and no
  management frames of ours in between.
* After the deauth the link stayed down **forever** — nothing re-joined.

## Root causes

### 1. No recovery after an AP-initiated deauth (fixed)

`lx_80211.c` handles a received deauth/disassoc by clearing `joined`, bringing
the link down and calling `lx_os_station_lost()` → `hakios_sta_lost()`. The sta
layer (`hakios.sta.c`) only fired the `HAKIOS_STA_LINK` event; nothing asked for
a new join, so Wi-Fi stayed dead until the next power cycle or reboot.

`hakios_sta_lost()` now re-queues the **standing** network (the boot-arg one,
which `ask_join_standing` leaves in `standing`) exactly the way the
power-cycle path does, bounded by `REJOIN_MOST` and reset by any word from
outside (join/scan/power/leave). iOS likewise rejoins the known network after
an involuntary loss.

This does not by itself explain *why* the AP deauths — that is AP-side /
environmental (it does not happen on every boot). It makes the link
self-healing so a transient deauth does not strand the phone.

### 2. wifid never starts (launchd gate — needs on-device confirmation)

In every log no `wifid` process issues `apple80211` ioctls and there is no
`PICASSO_EXEC` for it; the `apple80211: configd gets …` lines are configd's own
ioctls, not wifid's. `com.apple.wifid` is enabled (`PICASSO_JOBS … removed=0`,
it is not in `disabled.plist`) and is `RunAtLoad`+`KeepAlive`, yet `/usr/sbin/
wifid` never execs.

Prime suspect: `com.apple.wifid.plist` carries
`_LimitLoadToDeviceTree = ['wlan','marconi-wifi']`. launchd skips a job whose
named device-tree nodes are absent. The kernel reports `topo dt model
iPhone10,3`, i.e. it consumes the **Apple** device tree
(`DeviceTree.*.im4p`), *not* the Qualcomm `picasso-topology.dtb` (that DTB is
the UEFI/modem stage and contains no `wlan`/`marconi-wifi` node either — `wlan`
appears there only as a property value `qcom,entry-name`). HakiOS's `mkjobs.py`
pops `_LimitLoadToDeviceTree` for wanted jobs for exactly this reason.

Whether the iPhone10,3 Apple DT satisfies the gate cannot be confirmed without
the device: on retail iPhones wifid runs, so the genuine DT presumably has the
node — but picasso may boot a modified DT. **Confirm on hardware with
`launchctl print system/com.apple.wifid`** (or `launchctl list | grep wifid`);
if it is absent, the job was gated out and the fix is to drop
`_LimitLoadToDeviceTree` for `com.apple.wifid` in whatever plist/DT picasso
actually loads (the HakiOS approach), or add the node to the effective DT.

### 3. DHCP: kernel client gives up; real addressing is configd's

No OFFER in any log means the kernel DHCP client's broadcast is not getting a
reply it accepts (or replies are not matched back). Because ok-ssh still reached
the network, the broadcast *path* works — configd's own DHCP/`SIOCSIFADDR`
completed. The in-kernel client (`hakios.dhcp.c`) is therefore best treated as a
secondary/fallback mechanism; packet construction was verified correct
(broadcast ff:ff:ff:ff:ff:ff, 0.0.0.0→255.255.255.255, UDP 68→67, XID
"PICA", broadcast flag). `netprobe` does not eat DHCP packets.

The likely reason userspace DHCP is unreliable is that **wifid is not running**:
configd's IPConfiguration for Wi-Fi expects wifid for power/interface
enumeration before it drives DHCP fully. Fixing (2) is expected to restore the
configd DHCP path; the kernel client giving up is then harmless.

## Changes

* `wifi-ath10k/kernel-full/bsd/dev/hakios.sta.c` — auto-rejoin on involuntary
  loss (see §1). `libRaphaelWifi.a` **must be rebuilt** (this file is compiled
  by `scripts/build-raphael-wifi.py` into `kernel-full/bsd/dev/*.o`).

## What to look for on the next hardware boot

* After a deauth you should now see a fresh scan→auth→assoc→"THE NETWORK IS
  JOINED" instead of the link sitting down.
* `launchctl print system/com.apple.wifid` / presence of a `PICASSO_EXEC …
  wifid` line tells whether the launchd gate is really `_LimitLoadToDeviceTree`.
* `net_ports=1` only logs the first 96 port lines, so post-join unicast/broadcast
  data is invisible; raise the budget or add a targeted probe if DHCP still
  shows no OFFER after wifid runs.

## Not done / open

* Did not modify the DTB or plist for wifid — the effective DT and launchd
  override semantics need on-device verification first (a wrong guess could
  break boot). Documented the exact gate and the HakiOS fix to mirror.
* Did not chase the AP-side reason-2 deauth further: it is intermittent and the
  handshake/key-install path is verified clean; auto-rejoin is the correct
  kernel-side response.
