# Consolidated notes — iServices on non-Apple hardware

Date: 2026-11-27  
Scope: evidence collected by opencode2 and five Devin research workers for the question whether iCloud, iMessage/FaceTime and the App Store can work on a native iOS/XNU userland running on non-Apple ARM hardware, specifically Xiaomi Redmi K30 5G (`picasso`, SM7250).

This file is an index and decision aid, not a replacement for the detailed reports.

## Source reports

Detailed reports in this directory:

- `ids-imessage-facetime.md` and `ids-imessage-facetime-followup.md`
- `icloud-appleid-account.md` and `icloud-appleid-account-followup.md`
- `appstore-commerce-fairplay.md` and `appstore-commerce-fairplay-followup.md`
- `device-identity-activation-sep.md` and `device-identity-activation-sep-followup.md`
- `picasso-gap-prior-art-experiment-plan.md` and `picasso-gap-prior-art-followup.md`

Independent broad report by opencode2 in the `encantado` worktree:

- `/home/tritm/orca/workspaces/UniXNU-picasso-kd439/encantado/docs/research/iservices-nonapple.md`

## Evidence labels

- **FACT** — directly documented by Apple, project documentation, source code, or reproducible public evidence.
- **INFERENCE** — reasonable conclusion from those facts, not independently proven.
- **UNKNOWN** — no reliable public evidence found, evidence conflicts, or server policy is opaque/changes over time.

## Executive synthesis

1. **FACT:** iServices are not one app or one daemon. They are chains of local daemons/frameworks plus Apple server registration. Simplified chains include:
   - Apple Account/AuthKit/akd/accountsd;
   - activation/mobileactivationd/Albert;
   - APNs/apsd;
   - IDS/identityservicesd/imagent for iMessage/FaceTime;
   - AMS/appstored/itunesstored/installd/commerce/FairPlay for App Store.
2. **FACT:** On picasso, parts of the local userland already execute or are present in launch policy. That is only the lowest milestone. Daemon spawn is not Apple server acceptance.
3. **FACT:** Protocol implementations outside Apple devices exist. Beeper Mini/pypush/rustpush/OpenBubbles-class work shows that parts of APNs/IDS/anisette/validation-data are implementable in software. `pyicloud` shows useful iCloud API access from PCs. `ipatool` shows Apple-account-mediated free-license/encrypted-IPA download on non-Apple hosts.
4. **FACT/INFERENCE:** Those successes do not prove native iOS activation on non-Apple hardware. Most are PC/protocol clients, bridges, macOS-protocol clients, historical fragile work, or depend on identities/material derived from Apple platforms or on Apple's discretionary tolerance.
5. **FACT:** Strong positive App Store evidence is PC-client evidence only: current `ipatool` can authenticate an Apple Account, obtain licenses for free apps and download encrypted IPAs. It does not produce a decrypted runnable iOS executable.
6. **FACT:** Strong positive iCloud evidence is mostly web/API-client evidence: Drive/Photos/Contacts/Notes-like access from non-Apple PCs. This is categorically different from native device activation, APNs registration, Backup, first-device Keychain enablement, or iMessage registration.
7. **FACT/INFERENCE:** HakiOS has the closest claim relevant to picasso: a text-only developer claim of Apple ID 2FA/GrandSlam persistence plus source artifacts. This weakens the strongest form of “no SEP means no Apple account authentication”, but it is not reproducible proof of full iCloud/iMessage/App Store operation.
8. **FACT:** No credible public reproducible evidence was found for a complete category-5 result: native iOS/XNU on non-Apple ARM hardware with full native iCloud + iMessage + App Store server acceptance.
9. **INFERENCE:** The practical blocker is not simply “we do not understand the protocol” or “software cannot compute validation-data”. It is server-side trust/enforcement plus provenance of the device identity and DRM/keybag chain.
10. **UNKNOWN:** The exact current per-service enforcement matrix. Apple may apply different rules to macOS store clients, iOS devices, legacy protocol clients, new accounts, and unusual device classes. This must be measured rather than guessed.

## Corrected blocker model

### Older, too-absolute model

“No Apple Secure Enclave means all iServices are impossible.”

### Corrected model

Some consumer-protocol objects are software-reproducible, and some server flows can work from non-Apple hosts. The blocker is more specific:

- whether Apple server accepts this client family and device identity;
- whether the identity is self-created, macOS-like, donor-derived, or Apple-hardware-derived;
- whether durable registration depends on activation record, APNs client certificate, BAA/UCRT/manufacturing chain, FairPlay/keybag state, or account risk scoring;
- whether the service only needs an account session or also needs device registration/push/DRM.

## Claims taxonomy

| Category | Example | Reality | Relevance to picasso |
|---|---|---|---|
| macOS Hackintosh iServices | OpenCore serial/MLB/ROM/NVRAM fixes | Real for many users | Low transferability; macOS checks differ from iOS ARM64 activation/attestation |
| Reverse-engineered service client on PC/Android | Beeper Mini, pypush, rustpush, pyicloud, ipatool | Partly real, often fragile | Proves protocol pieces; does not prove native iOS activation |
| Bridge/relay | BlueBubbles, AirMessage | Real but uses a Mac/iPhone behind the scenes | Not a non-Apple-native solution |
| Corellium/virtual iOS | Corellium, vphone-class research VMs | Boot/root/research useful, Apple services limited/unsupported | Does not solve server trust |
| Native XNU/iOS-like userland on non-Apple ARM | HakiOS, Open Mapple claims | Closest prior art; partial/self-reported | Worth deep study; not yet public reproducible proof |
| Full native iServices on non-Apple ARM hardware | Reddit-style claim | No strong public proof found | Central unresolved question |

## Notable projects and what they prove

| Project/claim | Strong evidence | Does not prove |
|---|---|---|
| `majd/ipatool` | Apple Account auth, free-license acquisition, encrypted IPA download on non-Apple hosts; even free download is commerce/license | Native App Store on iOS/picasso; paid purchase/IAP; decrypted runnable iOS app |
| `pyicloud` family | Real limited iCloud web/API access from non-Apple PCs | Native iCloud device activation, APNs registration, Backup, first-device Keychain |
| Beeper Mini / pypush / rustpush / OpenBubbles | Important protocol evidence for iMessage/APNs/IDS/anisette/validation-data; some native-client behavior historically real | Hardware-independent durable registration accepted by Apple today |
| BlueBubbles / AirMessage | Practical iMessage access | Anything without a Mac/iPhone bridge |
| Corellium | Powerful iOS research environment | iCloud/App Store support; server trust acceptance |
| HakiOS | Closest partial claim: Apple ID 2FA/GrandSlam persistence said to work; useful source artifacts | Full reproducible iCloud/iMessage/App Store chain |
| Open Mapple | Potentially important boot/userland prior art; anonymous App Store browsing claim | Server acceptance or commerce; claim still unproven |
| vphone/vphone-cli | Research boot/app execution and local activation patching | Apple server-accepted activation |

## Hardware/trust elements

| Element | Current assessment |
|---|---|
| SEP UID/GID and hardware keychain | Not present on picasso. Software keystore/AES compatibility is not equivalent to Apple Data Protection. |
| SIK/SCRT → UIK/UCRT → BAA manufacturing/account chain | Still the strongest hard-trust model. No credible public evidence of producing server-accepted iOS UCRT/BAA/manufacturing-chain identity purely on non-Apple hardware. |
| activation record / DeviceCertificate / APNs client certificate | Critical for push/IDS. Local activation patching is not equivalent to Apple server activation. |
| anisette/validation-data | Software-reproducible in some client families; not equivalent to full SEP attestation. Exact per-service server requirements remain unknown. |
| FairPlay/DRM | Distinct from account login and from IPA download. `ipatool` downloading encrypted IPA does not solve execution/decryption. |
| phone-number iMessage handle | Practically blocked on picasso because carrier/baseband/SMS path is absent. Email-handle research is the only plausible path. |

## Practical experimental ladder for picasso

Do not jump directly to “make iCloud work”. Measure server/client boundaries in order:

1. **Inventory**: daemon labels, executables, launchd state, whether processes persist or exit.
2. **Keychain protection-class probe**: observe the first OSStatus/domain failure without storing secrets. HakiOS evidence suggests this may be an early Apple-ID blocker.
3. **Apple ID UI/2FA progression**: does the flow fail locally, at keychain persistence, at GSA/network, or after server response?
4. **Activation/APNs observation**: determine whether Albert/APNs issuance fails locally or server-side. Do not log sensitive tokens.
5. **AMS bag/catalog test**: distinguish anonymous storefront/catalog construction from account/commerce token failure. HakiOS/Open Mapple make this a cheap falsifiable test.
6. **Email-only IDS path**: only after push identity and Apple account session evidence exist.
7. **App Store free-license path**: only after account/commerce/local store request construction is understood; encrypted download and FairPlay execution are separate milestones.

## Open questions

- Exact current server enforcement matrix per service and client family.
- Whether HakiOS Apple ID 2FA/GrandSlam persistence is independently reproducible.
- Whether Open Mapple anonymous App Store browsing is real catalog rendering or only local UI.
- Exact validation-data format and acceptance rules for iOS 16.7.16-class clients.
- Whether any durable iMessage registration can be achieved without Apple-hardware-derived identity/material.
- Where FairPlay would fail first on picasso: license acquisition, keybag/page-in, or daemon absence.

## Safety and legality boundaries

- Use only hardware and Apple accounts owned by the user, preferably a dedicated test account.
- Do not use serials, UDIDs, certificates, validation material, or credentials of other people's devices.
- Do not bypass Activation Lock, DRM/FairPlay, Apple server validation, or 2FA.
- Do not log authentication tokens, keys, passwords, or push certificates.
- Observation and interoperability research are acceptable; server abuse and identity theft are not.

## Current Wi-Fi checkpoint, for continuity

Wi-Fi work is paused, not abandoned:

- v51 release test images were packaged for BDF experiments (`bdf_g7a.bin`, `bdf_g7ac.bin`, `bdwlan.b33`, default) but fastboot became wedged before a valid test capture.
- `libRaphaelWifi` compile with the new optional `wifi_regdb=1` path succeeded.
- A later full kernel build failure was due to invoking the build without the Raphael force-link path, not due to a compile error in the Wi-Fi source. The correct incremental path is `scripts/build-picasso-wifi-kernel.sh` or an equivalent `RAPHAEL_ARCHIVES` force-load invocation.
- Tomorrow's first Wi-Fi task should be to resume from the v51/v52 state, not to restart investigation from scratch.
