# Settings > Wi-Fi: what scanning needs, and what this tree now answers

Goal: Settings.app lists the networks the radio hears. Joining from Settings is
explicitly a bonus; the boot-arg auto-join (`wifissid=`/`wpass=`) must keep
working untouched.

## The call chain

```
Settings.app
  -> WiFiManager / MobileWiFi.framework (WiFiDeviceClient XPC client)
  -> com.apple.wifid (XPC server; launchd job, released by the jobs patch)
  -> IO80211.framework -> Apple80211* -> SIOCGA80211 / SIOCSA80211 ioctls on a socket
  -> bsd/dev/hakios.net.c net_ioctl() -> hakios_apple80211_ioctl()
       (wifi-ath10k/kernel-full/bsd/dev/hakios.apple80211.c)
  -> hakios_sta_ask_scan() -> bsd/dev/hakios.sta.c worker thread
  -> boundary ops in wifi-ath10k/wifi/lx/src/lx_80211.c
  -> ath10k hw_scan over the wiphy channels (~4 s)
  -> results: SCAN_RESULT (11) gets, one BSS per request, EIO when exhausted;
     KEV_IEEE80211_CLASS/subclass 1 event 10 (SCAN_DONE) on PF_SYSTEM
```

wifid finds en0 through the IOKit objects `HakiosWLANStart()` publishes in
`wifi-wcn3990/source/hakios.wlan.cpp` (compiled into `libRaphaelWifi.a` by
`scripts/build-raphael-wifi.py`): an `IO80211Controller` and an
`IOEthernetInterface` (IO80211Interface is absent from this prelink) carrying
`IO80211InterfaceRole = "Infrastructure"` and `IOInterfaceName = "en0"`. The
interface service deliberately has **no** user client: IO80211.framework's open
fails, it logs "Falling back to IOCTL path", and every Apple80211 request is an
ioctl — which is the path the shim answers.

## What wifid asks before it will scan

From boot logs of the sibling stack (docs/wifi-handoff) and the request table in
the shim, enumeration is a series of *gets*:

| type | name | needed for |
|---|---|---|
| 12 | CARD_CAPABILITIES | WPA2/PMF/SAE capability bits; wrong bits -> "Unable to join" |
| 19 | POWER | radio on/off, per-radio state words |
| 27 / 254 | SUPPORTED_CHANNELS / HW_SUPPORTED_CHANNELS | the channel list (4824 B) |
| 207 | CHANNELS_INFO | per-channel flags rows (10016 B) |
| 70 | WOW_ENABLED | wake-on-wireless; answer 0 |
| 96 | VIRTUAL_IF_ROLE | en0 is a physical infrastructure station; answer 0 |
| 97 | VIRTUAL_IF_PARENT | no virtual parent; answer zero bytes |
| 106 | RSSI_BOUNDS | {version,min,max,threshold}; without it wifid keeps the threshold at 0 and calls every network "Below minimum RSSI threshold" |

Then, when Settings triggers a scan: `sets 10 (SCAN_REQ)` with a 5456-byte
`apple80211_scan_request`, `gets 11 (SCAN_RESULT)` polled until EIO, event 10.

## What was missing here

1. **GET 70/96/97/106 returned EOPNOTSUPP.** The raphael shim
   (`wifi-ath10k/kernel-full/bsd/dev/hakios.apple80211.c`) predated the newer
   `wifi-wcn3990/source/hakios.apple80211.c`, which already answers all four
   (ported from Coachz/pong-wifi hardware results). Every refused get is logged
   `REFUSED`; wifid treats a refused capability query as "not supported" and the
   device never becomes scannable.
2. **`set_scan` demanded `req_len == 5456` exactly.** The layouts were pinned to
   iOS 16.5; iOS 16.7.16's `apple80211_scan_request` may be larger. A larger
   request was EINVAL -> scan refused outright.
3. The record layouts lived inside the .c, so nothing outside the kernel build
   could pin them.

## What changed

- `wifi-ath10k/kernel-full/bsd/sys/hakios.apple80211.h` (new): the Apple80211
  record layouts (`apple80211req`, channel, channels, channels_info,
  scan_request, scan_result, assoc, link_changed, rssi_bounds), the
  `_Static_assert`s, and the channel MHz<->number/fill helpers as
  `static inline`. Portable C only, same pattern as `hakios.sta.h`.
- `wifi-ath10k/kernel-full/bsd/dev/hakios.apple80211.c`:
  - includes the header; layouts/helpers removed from the .c;
  - GET 106 -> `{1, -95, -40, -85}`; GET 70/96 -> `{version=1, value=0}` (or
    `req_val` when no buffer); GET 97 -> zero-byte reply;
  - `set_scan` accepts `req_len >= offsetof(names)` (0x1318) — every field it
    reads ends there — and copies `min(req_len, sizeof)` into a zeroed buffer,
    so a longer 16.7 request parses and a shorter one zero-fills the tail;
  - request-type names for 70/96/97 added to the log table.
- `scripts/tests/picasso-apple80211-layout-host.c` +
  `scripts/check-picasso-apple80211-layout.py`: host fixture pinning all sizes
  and offsets plus the channel arithmetic and the rates-element walk
  `give_network()` does.

## Joining another network from Settings (W8)

The r20 log (`/tmp/kd439-wifi-logs/r20-settings-join-hang.log`) shows the tap never
reaches the station: **no ASSOCIATE (20), no DISASSOCIATE (22), and no
SSID-targeted SCAN_REQ** in the whole boot — the only join that ever ran was the
boot-arg one. What wifid does instead is spam `sets 383` (4104 bytes, request
type unnamed in Apple's public headers) — refused `EOPNOTSUPP` 475 times — while
Settings' Preferences process burns CPU and the UI hangs.

Request 383 is wifid/corewifi's **auto-join scan**: it asks for several network
names at once (the candidate list), and the framework logs `AUTO-JOIN: Scan
FAILED` when it is refused. HakiOS's `hk_apple80211.c` (iOS 16.5 userland, same
request numbering) answers it as a scan of every channel without reading the
payload, and accepts sets 365/419 (also unidentified, 136-byte class requests)
as taken. Ported here.

Two other refusals feed the same stall: `gets 51 (COUNTRY_CODE)` — without an
answer wifid logs "cannot get countryCode" and the auto-join pass never gets
going — and `gets 12 (CARD_CAPABILITIES)` bits that lacked TKIP (1), TKIPMIC
(12), PMF (52) and SAE (75). iOS's `_performAssociation` fails `-3903` *before*
issuing ASSOCIATE when the card does not advertise TKIP and the network offers
it ("mixed"/TKIP-group APs), and builds no join at all for WPA3 networks without
the SAE bit. The bit set is now the one verified against iOS 26's IO80211 and
wifid (and Apple's own `AppleBCMWLANCore::getCARD_CAPABILITIES`):
`{1,2,3,6,9,10,12,14,17,19,52,75}`, FT (33) deliberately unset. The earlier
raphael-only patch bits (byte 6 bit 0 = bit 48, byte 9 bit 3 = bit 75) are
subsumed: SAE stays at 75, PMF moves to the verified bit 52.

Also ported from HakiOS: `set 51` stores the country (get answers it, default
"US", never applied to the radio's channel list), and `give_network()` now packs
as many *whole* information elements as fit (`apple80211_elements_fit`) instead
of sending zero elements when they did not all fit — a truncated element list
with no RSN element is exactly what makes the framework build no join.

New answered gets, layouts from Apple's own `apple80211_ioctl.h` /
`apple80211_var.h` (the same structs IO80211.framework fills on the other side):

| type | name | answer |
|---|---|---|
| 5 | POWERSAVE | `req_val` = 0 (disabled; the station does no 802.11 power save) |
| 6 | PROTMODE | `{version, AUTO, 0}` — CTS/RTS-CTS protection, not the cipher |
| 8 | RATE | `req_val` = 0 (rate not followed), only while joined |
| 14 | PHY_MODE | `{version, supported vector (AUTO|11A|11B|11G|11N|11AC), active}` — 11N on 2.4 GHz, 11AC on 5 GHz while joined |
| 17 | NOISE | `{version, 1 radio, dBm, -95 dBm everywhere}` while joined, ENXIO otherwise (same shape as RSSI) |
| 51 | COUNTRY_CODE | 3 bytes + NUL from `country_code` |

Still refused: 115 `POWER_DEBUG_INFO` (1288-byte debug dump), 387 (configd,
37 bytes, unidentified private type), INT_MIT (18), MCS (57), SCAN_REQ_MULTIPLE
(86), SCANCACHE_CLEAR (90) — none observed to gate a join; HakiOS refuses them
and joins from Settings.

### What to look for on the next hardware boot

```
apple80211: wifid sets 383 (?), value 0, 4104 bytes (a scan for several names: a scan of every channel): answered
apple80211: wifid gets 51 (COUNTRY_CODE) ... answered
apple80211: the station says: a scan is over, 0          (per 383-driven scan)
apple80211: wifid sets 20 (ASSOCIATE) ... (a join: ...)
apple80211: the station says: a join is over, 0
apple80211: in this run: set 383 (?) N times, answered N times
```

If ASSOCIATE never appears after answered 383 scans, the remaining suspects are
the "failed to become routable interface" wait (configd's `IOEthernetInterface`
user-client open is MACF-denied — see `configd_open where=denied` — which is a
kernel-policy issue, not this shim) or a private Wi-Fi address request at assoc
offset 0x1fc that the station layer does not yet honour (privacy, not a hang).
HakiOS also never got *native auto-join* to send ASSOCIATE (K44); if picasso's
tap routes through the same path, the fallback is a wifid-join request like
Settings issues directly.

## Deliberately not changed

- **wifid launchd state**: already enabled — `runtime_enabled_jobs` in
  board.toml and `patches/picasso-runtime-jobs-xnu.patch` release it; boot logs
  show wifid issuing the ioctls above.
- **`ifaceuc=1` / `netstack=1`** (`hakios.wlan.cpp`): single-variable A/B on the
  sibling stack falsified `ifaceuc` for the Settings *detail-page* freeze and
  `netstack` entirely; they stay opt-in. The interface UC is also what lets
  IO80211.framework try the UC path instead of the proven ioctl fallback —
  leaving it off keeps wifid on ioctls.
- **`netsvc=1`**: writes an Ethernet/DHCP service plist for configd. Addressing
  is already done by the kernel-side `hakios.dhcp.c` client; not needed for
  listing networks.
- **Private Wi-Fi address (assoc offset 0x1fc)**: now named in the layout but
  unused — `hakios_sta_join` has no per-network address and `lx_80211` keys
  `vif->addr` at interface creation. Ignoring it joins with the radio's real
  address (a privacy gap, not a join failure).
- **Request 387** (seen `gets 387 (?) ... REFUSED` from configd): unidentified
  iOS-private type; still refused — answering zeros would fake a value.
- **SCAN_REQ_MULTIPLE (86), SCANCACHE_CLEAR (90)**: still EOPNOTSUPP; none
  observed from wifid on this stack.
- Boot-arg budget: no new arguments. Everything above is default-on and does
  not touch the join path (`wifissid=`/`wpass=` standing join unchanged).

## Boot log to confirm on hardware

```
apple80211: wifid gets 70 (WOW_ENABLED) ... answered
apple80211: wifid gets 96 (VIRTUAL_IF_ROLE) ... answered
apple80211: wifid gets 97 (VIRTUAL_IF_PARENT) ... answered
apple80211: wifid gets 106 (RSSI_BOUNDS) ... answered
apple80211: wifid sets 10 (SCAN_REQ), value .., 5456 bytes (a scan: ...)
apple80211: lx: THE DRIVER IS ASKED TO SCAN n channels ...
apple80211: wifid gets 11 (SCAN_RESULT) ... answered   (repeated per BSS, then EIO)
apple80211: in this run: get 11 (SCAN_RESULT) N times, answered N times
```

If `gets 11` never appears after a `sets 10`, the scan itself failed — look for
`lx: THE DRIVER IS ASKED TO SCAN` and its result, and `the station says: a scan
is over`. If Settings still shows an empty list with all of the above answered,
the remaining suspect is the IO80211 user-client/XPC surface (the detail-page
freeze the sibling stack never solved), not the ioctl path.
