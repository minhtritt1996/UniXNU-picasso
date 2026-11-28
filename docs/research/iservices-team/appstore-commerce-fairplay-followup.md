# Follow-up: public claims about App Store / commerce / FairPlay on non-Apple hardware

Date: 2026-11-27  
Scope: research addendum to `appstore-commerce-fairplay.md`. This document evaluates public claims and projects only. It does not test picasso, modify boot images, or provide instructions for piracy, DRM/FairPlay bypass, receipt forgery, abuse of Apple services, or reuse of another person's identity/credentials.

## Evidence labels

- **FACT**: directly documented by a primary repository, issue tracker, project documentation, or source code cited here.
- **INFERENCE**: reasoned interpretation of those facts; not independently reproduced on picasso.
- **UNKNOWN**: claim exists but evidence is missing, ambiguous, or not reproducible enough to treat as established.

## Executive summary

1. **FACT:** The Reddit/social-media claim space is real but imprecise. The strongest current evidence is not “the native iOS App Store works on Android hardware”; it is that **PC-side App Store clients**, especially `majd/ipatool`, can authenticate an Apple Account, obtain a license for a free app, and download an **encrypted** IPA on Linux/Windows/macOS. Recent upstream releases restored this after repeated Apple protocol changes.
2. **FACT:** `ipatool` treats even a free app as commerce: download fails with “license is required” unless the account already owns the app or the tool first obtains a license. Its `purchase` implementation explicitly supports only zero-price apps; it does not perform paid purchases or IAP. This **confirms** the earlier report's conclusion that “download free is still commerce + license server-side.”
3. **FACT:** Current `ipatool` no longer looks like a simple collection of static headers. It locally provisions a software client identity, executes pinned Apple macOS Store/ADI/FairPlay components inside an emulator, performs SAP/anisette/kbsync operations, and receives server-provisioned state. It uses the host machine's network MAC as a store GUID. This weakens any absolute claim that every App Store license/download flow always requires a physical Apple device certificate.
4. **INFERENCE:** That weakening does **not** transfer directly to picasso. `ipatool` is a PC/macOS-protocol storefront client, not the native `AppStore.app`/`appstored` iOS stack running on Qualcomm hardware. Apple can apply different acceptance rules to different client families, and iOS-native activation/FairPlay/keybag expectations remain unproven on picasso.
5. **FACT:** Upstream `ipatool` still downloads iOS IPAs in encrypted form. It writes download-time license metadata such as SINF into the package, but does not decrypt the iOS executable or provide a runnable app. Its newer macOS `.pkg` decryption is a separate package format/path and is not proof that iOS Mach-O FairPlay has been solved by the same tool.
6. **FACT:** Current public offline iOS IPA decryptors generally separate decryption from credential bootstrap. `EthanArbuckle/fairplay-decrypt` and `londek/ipadecrypt` decrypt on macOS/Linux using a reusable per-account FairPlay credential, but their published bootstrap path still requires a supported jailbroken Apple device and an owned app once per account. `DrWhax/unfairplay` instead starts from an enrolled Mac. These are not evidence of decryption from zero with no Apple-controlled enrollment secret.
7. **UNKNOWN:** A September 2026 public claim by Kağan Işıldak says full IPA decryption and FairPlay key generation worked in “pure emulation” without a physical iPhone. I found no public reproducible implementation or test vectors sufficient to accept that as established. The later `ipatool` architecture makes parts of the claim technically plausible, but it still does not publicly demonstrate end-to-end iOS IPA decryption from zero with no Apple hardware/enrollment-derived secret.
8. **FACT/INFERENCE:** HakiOS social posts saying “app store is fixed” are not evidence of commerce. Current HakiOS source/comments instead document local storefront patching, `fairplayd` immediately exiting, App Store “Cannot Connect,” unsigned/unauthorized token requests, and an expected attestation wall. HakiOS project documentation explicitly says no XNU-on-phone project can run Apple account/activation/iMessage/services. No public evidence was found of a native App Store purchase/download/install/launch chain on HakiOS or vphone-class systems.
9. **Conclusion revision:** revise the hardware-identity conclusion only in scope and wording. The evidence no longer supports saying “all App Store commerce/download flows necessarily require real Apple hardware identity.” It does support the narrower conclusion: **native iOS App Store commerce/execution on picasso remains unproven and likely blocked by server-side trust plus local FairPlay/runtime state; PC-protocol clients prove a different, weaker proposition.**

## Classification framework used here

Each claim is classified on five independent axes:

1. **Client type:** PC/server-side storefront client vs native `AppStore.app` on a non-Apple iOS device.
2. **Artifact:** encrypted IPA/package only vs decrypted executable vs app actually executing.
3. **Commerce type:** free license, previously purchased app, new paid purchase, redownload, or IAP.
4. **Identity dependency:** Apple Account only, host/software-generated anisette, Apple server-provisioned client state, enrolled Mac/jailbroken iOS device secret, or genuine manufacturing-backed iPhone identity.
5. **Time/status:** historical, currently maintained, user-confirmed, or merely claimed.

These axes matter because many viral claims collapse “authenticated,” “downloaded an IPA,” “decrypted an IPA,” “installed an IPA,” and “App Store works” into one statement.

## Compact claim matrix

| Project/claim | Date/status reviewed | Exact demonstrated/claimed capability | Artifact | Identity dependency | What it proves for picasso |
|---|---|---|---|---|---|
| `majd/ipatool` | Current upstream, v2.8.x/Nov 2026; users confirmed Linux auth/download after outage | Account auth, free-license acquisition, owned-app encrypted IPA download; no paid purchase/IAP | Encrypted iOS IPA; macOS `.pkg` path is separately decrypted | Apple Account + software-provisioned store/anisette state + host MAC + Apple proprietary client code in emulation | Proves PC-client commerce/download can work without an iPhone; does not prove native iOS App Store or execution |
| `ipatool-cpp` / `ipatool-rs` / Python/WebUI derivatives | Mixed current/historical; mostly 2024-2026 | Same download/free-license family; several broken/repaired as Apple changed auth | Usually encrypted IPA | Same account/protocol family | Corroboration only; little independent weight |
| AltStore/AltServer | Current; important Oct-Nov 2026 anisette enforcement evidence | Apple developer-service signing/sideloading to real iOS devices | Resigned non-App-Store IPA | Apple Account + host anisette + target device UDID/provisioning | Proves some Apple auth accepts non-iOS host proof; proves nothing about App Store license/download |
| SideStore/anisette-v3 | Current infrastructure | Supplies client proof for sideload signing/refresh | No App Store artifact | Software-provisioned client identity; target remains real iOS device | Shows anisette is not identical to physical iPhone possession; endpoint scope still differs |
| HakiOS social claim | Nov 2026; contradicted/undefined by project docs/source reviewed at commit `62e09f8` | Viral “app store is fixed” / Apple Account headline; no documented purchase/download/install chain | None demonstrated | Local activation/storefront patches; no accepted server trust chain shown | Not evidence of native services on Qualcomm |
| vphone/vphone-linux | Active 2026 research VMs | Local iOS boot/UI; externally decrypted apps can run in modified research guest | External decrypted IPA, not store download | Emulated SEP/local patches; Apple services documented as blocked or unsupported | VM/app execution alone does not imply commerce feasibility |
| `fairplay-decrypt` / `ipadecrypt` | Current Oct-Nov 2026 releases | Offline decryption of owned iOS IPAs after one-time credential mint | Decrypted iOS executable/package | Valid account/license plus credential documented as minted once on jailbroken Apple device | Proves offline decryption is possible after bootstrap; not standalone picasso capability |
| `DrWhax/unfairplay` | Active late 2026 | iOS IPA decryption using enrolled-Mac FairPlay model | Decrypted iOS executable/package | Real/enrolled Mac and matching lawfully acquired app | “No physical iPhone” is not “no Apple hardware/enrollment” |
| Kağan pure-emulation claim | Sep 2026 social claim | Full IPA decryption/key generation with no physical iPhone | Claimed decrypted IPA | Unclear/unpublished | Interesting but unverified; cannot carry conclusions |

## Serious projects and claims

### 1. `majd/ipatool` — strongest positive evidence, but only PC-client evidence

- URL: https://github.com/majd/ipatool
- Current upstream evidence reviewed: main commit `3b02b4c55576562f2a55284cda9db9a4411d3067` (2026-11-18); release line v2.8.x in November 2026.
- Status: **current, actively maintained, but cat-and-mouse**; issue tracker still shows edge-case auth/storefront failures after v2.8.1.
- Client type: **PC/account storefront API client** on macOS, Linux, Windows, and jailbroken-iOS builds; not the native App Store UI stack on a target iOS device.
- Capabilities: search, list versions/purchases, obtain a license for free apps, download package versions for apps owned by the authenticated account.
- Commerce limits: source rejects `Price > 0` in `Purchase`; download maps server “license not found” to `ErrLicenseRequired`. Therefore: **free license yes; existing owned paid app redownload yes in principle; new paid purchase no; IAP no.**
- Artifact: iOS output is a distribution IPA plus license metadata/SINF patching; **not a decrypted executable**.
- Receipt/FairPlay handling: handles server-returned SINF/license metadata for packaging; does not implement StoreKit receipt validation, AppTransaction, IAP, or iOS executable decryption.
- Identity dependency: valid Apple Account is mandatory. Current implementation additionally performs local software-client provisioning and Apple-server provisioning. It uses host MAC-derived GUID material, generates or persists a software identity, and executes pinned Apple macOS Store/ADI/FairPlay binaries in a Unicorn-based runtime. It does not require the user to own an iPhone for the PC download path, but it absolutely depends on Apple server acceptance and Apple proprietary client logic.
- Evidence of current operation: after the November 2026 authentication outage, users in issue #642 reported successful Linux authentication and an owned-app IPA download using the new Store AMD/provisioning approach; later v2.8.x issues are mostly edge cases rather than total non-operation. Examples: https://github.com/majd/ipatool/issues/642 and https://github.com/majd/ipatool/issues/648.
- Historical instability: Apple protocol/server changes caused broad outages in 2025-2026, including issue #357 and later SAP/anisette authentication failures. See https://github.com/majd/ipatool/issues/357, https://github.com/majd/ipatool/issues/437, and https://github.com/majd/ipatool/issues/522.

**Assessment — FACT:** `ipatool` is real evidence that Apple can, at least sometimes and for at least some accounts/apps, issue free licenses and encrypted iOS IPAs to a non-Apple host running a reconstructed/emulated macOS store client. **FACT:** it is not evidence that the IPA can be executed without solving FairPlay, nor that the native iOS App Store works on picasso.

### 2. `Sorvigolova/ipatool` / ipatool-cpp — derivative evidence, same class

- URL: https://github.com/Sorvigolova/ipatool
- Status: active port/derivative as of late 2026.
- Capabilities: authenticates, obtains free licenses, downloads owned iOS IPAs, and decrypts macOS `.pkg` packages through emulated Apple Store/FairPlay components.
- Identity dependency: valid Apple Account plus locally emulated Apple components and host identity; no physical iPhone for downloading.
- Artifact: iOS IPA remains encrypted; only macOS package decryption is claimed.

**Assessment — FACT/INFERENCE:** corroborates the architecture and demand for this class of tool, but because it is derivative rather than independent, it adds little evidentiary weight beyond upstream.

### 3. `Kosthi/ipatool-rs`, `NyaMisty/ipatool-py`, `1ookup/ipatoolpy`, wrappers/WebUIs — same protocol family, weaker evidence

- URLs: https://github.com/Kosthi/ipatool-rs, https://github.com/NyaMisty/ipatool-py, https://github.com/1ookup/ipatoolpy, https://github.com/jschmudd14/pyIPATool-WebUI
- Status: mixed. `ipatool-rs` presents itself as a Rust rewrite for current auth; `ipatool-py` and related older Python clients have repeated authentication/download issues in 2024-2026 trackers.
- Capabilities claimed: account sign-in, free license acquisition, encrypted IPA download, sometimes historical version selection.
- Artifact: encrypted IPA only in the normal path.
- Identity dependency: valid Apple Account; protocol emulation/anisette depending on generation. No native device execution proof.

**Assessment — FACT:** these projects show broad replication of the PC-client download use case. **INFERENCE:** they do not add independent proof of feasibility beyond upstream because they share the same private protocol assumptions and failure modes. Their trackers are useful evidence that Apple can and does change server-side enforcement.

### 4. iOS-local ipatool ports and GUI wrappers — not evidence for non-Apple iOS

- URLs: https://github.com/dlevi309/ipatool-ios, https://github.com/MynameisDell/AppForge
- Status: `ipatool-ios` had a February 2026 “no longer working” issue; AppForge claims a broad modern workflow but was not treated as independently verified here.
- Client type: jailbroken-iOS or device-local tooling, often backed by the same store protocol.
- Artifact: may download encrypted IPA; some claim additional decryption workflows.

**Assessment — FACT/UNKNOWN:** even if they work on jailbroken Apple devices, they do not answer picasso's non-Apple-hardware question. Broad GUI claims without reproducible artifacts remain **UNKNOWN**.

### 5. AltStore / AltServer — useful identity evidence, not App Store commerce evidence

- URLs: https://github.com/altstoreio/AltStore, https://faq.altstore.io/altstore-classic/how-to-install-altstore-windows, https://github.com/altstoreio/AltStore/issues/968, https://github.com/altstoreio/AltStore/pull/1834
- Status: current and maintained.
- Capability: sideloads/resigns arbitrary IPAs using the user's Apple ID/personal developer certificate and installs them on a real iOS device through AltServer/device pairing.
- Commerce: **none**. It does not obtain App Store licenses, download App Store IPAs, create receipts, or handle FairPlay app licenses.
- Identity dependency: valid Apple Account, target iOS device UDID/provisioning, and anisette/authentication data generated through Apple client components. Historically macOS used local AuthKit paths; Windows relies on Apple iTunes/iCloud components.
- 2026 evidence: AltStore issue/PR discussion says Apple rejected Android-style CoreADI/client mismatches while Windows ADI-style anisette still worked for some flows. This is strong evidence that Apple validates consistency of client identity and can change enforcement server-side.

**Assessment — FACT:** AltStore proves Apple developer-service authentication can sometimes be performed from non-iOS host machines with Apple Account + software-generated/provisioned anisette. **FACT:** it does not prove native App Store commerce on non-Apple hardware; the final installation target is still a real iOS device and the app is resigned outside App Store commerce.

### 6. SideStore / anisette-v3 infrastructure — stronger evidence about software provisioning, still not commerce

- URLs: https://docs.sidestore.io/docs/advanced/anisette, https://github.com/SideStore/omnisette-server
- Status: current ecosystem infrastructure.
- Capability: supplies anisette data used during app signing/refresh. SideStore documentation says the server “spoofs a Mac” and does not receive account credentials.
- Commerce: none.
- Identity dependency: software-provisioned client identity plus Apple server interaction; target remains a real iOS device for sideloaded installation.

**Assessment — FACT:** this is further evidence that anisette-like machine proof is not synonymous with possession of a physical iPhone. **INFERENCE:** however, the fact that developer-service signing accepts such proof does not imply iOS-native App Store/activation/FairPlay endpoints accept the same proof, especially when the client claims to be an iPhone rather than a Mac/Windows client.

### 7. HakiOS / HackiOS viral claims — currently unsupported for services

- URLs: https://github.com/oosexgang/hakios-xnu-kernel, https://hackios-web.vercel.app/en/docs/comparison, https://github.com/oosexgang/hakios-xnu-kernel/blob/main/components/apple-id/src/inject_store.c, social mirrors of `@hacki_os`
- Relevant dates: late October-November 2026. A social post dated 2026-11-16 says “app store is fixed”; another retweeted headline says “REAL iOS with iMessage and Apple Account Installed on Xiaomi.”
- Primary-source counterevidence:
  - HakiOS comparison documentation says no XNU-on-phone project can run Apple account, activation, iMessage, or other Apple services.
  - `components/apple-id/src/inject_store.c` documents that bag endpoints are reachable and storefront values can be locally supplied, but the App Store still fails. The comments describe `fairplayd.H2` repeatedly exiting immediately, AMS waiting in a FairPlay Mach call, subsequent “Cannot Connect to App Store,” and token requests lacking acceptable authorization/signing.
  - The same research comments explicitly frame a remaining server-side attestation wall.
- Client type: native iOS userland on Qualcomm/Android hardware — the category that matters for picasso.
- Artifact/commerce: no public evidence of license issuance, encrypted IPA download, install, receipt, FairPlay launch, paid purchase, or IAP.

**Assessment — FACT:** the project has sophisticated local instrumentation and may have fixed some UI/deadlock symptoms. **UNKNOWN/unsupported:** the social phrase “app store is fixed” does not define what was fixed and is contradicted as a commerce claim by the project's own documentation. **INFERENCE:** this is not evidence that native App Store services work on non-Apple hardware.

### 8. vphone-cli / vphone-linux — local iOS VM success is not Apple-service success

- URLs: https://github.com/Lakr233/vphone-cli/discussions/175, https://github.com/Lakr233/vphone-cli/issues/393, https://github.com/kaganisildak/vphone-linux, https://www.darkwirelabs.com/articles/from-app-store-to-virtual-iphone-with-vphone/, https://github.com/gun2o2o/IPADecryptor
- Status: active research ecosystem in 2026.
- Primary evidence: vphone issue #393 says Apple ID sign-in was blocked by SEP issues; discussion #175 contains mixed anecdotes but no reproducible service compatibility matrix. vphone-linux documents a local activation patch that reports the guest activated and separately documents suppressing sign-in sheets/trimming App Store services.
- Dark Wire Labs shows an App Store app can be brought into vphone only after downloading an encrypted IPA with a PC client and decrypting it using a Mac-enrollment-derived FairPlay model, then installing the decrypted app. That is an impressive interoperability result, but it is not native App Store commerce inside the VM.
- `IPADecryptor` claims no physical iOS device is needed, but it requires an Apple Silicon Mac and a virtual jailbroken iPhone; its own documentation notes App Store sign-in/HWID limitations.

**Assessment — FACT:** virtual iOS research environments can run apps when the app is externally obtained/decrypted and local policy is modified. **FACT:** this does not show Apple-account-backed native App Store acquisition working in the guest. **INFERENCE:** picasso cannot use these results as proof of service feasibility because picasso lacks both Apple's virtual research platform and a genuine activation/enrollment chain.

### 9. `EthanArbuckle/fairplay-decrypt` — strong evidence about offline decryption, with a device bootstrap caveat

- URL: https://github.com/EthanArbuckle/fairplay-decrypt
- Created: 2026-10-19; active and widely starred as of November 2026.
- Capability: pure-Python offline decryption of authorized encrypted IPAs using SINF/SUPF data and a reusable per-account 16-byte FairPlay credential.
- Platform: decryption runs on macOS and Linux.
- Bootstrap: published credential retrieval requires a supported jailbroken device with at least one owned App Store app installed. Apple Arcade uses a separate credential.
- Execution: none; output is a decrypted package for analysis/install workflows elsewhere.

**Assessment — FACT:** downloaded iOS app executables can be decrypted off-device once the correct account credential is already available. **FACT:** the documented public bootstrap still depends on a real jailbroken Apple device. **INFERENCE:** this weakens the simplistic statement “FairPlay decryption inherently must happen on the original physical iPhone,” but it does not establish “no Apple hardware or enrollment-derived secret is ever needed.”

### 10. `londek/ipadecrypt` — integration evidence, same bootstrap caveat

- URL: https://github.com/londek/ipadecrypt
- Status: v0.9.0 released 2026-11-21, explicitly syncing its App Store engine with `ipatool` v2.8.1 and integrating the `fairplay-decrypt` breakthrough.
- Capability: end-to-end download + patch + decrypt workflow for owned apps; offline decryption for multiple architectures in many cases, with on-device fallback.
- Bootstrap: a jailbroken device is needed once per Apple Account to mint the reusable credential.
- Execution: decryption only; not a general runtime.

**Assessment — FACT:** the download/decrypt pipeline is current and reproducible enough to have active releases. **FACT:** it still does not demonstrate a no-Apple-hardware-ever workflow under its own documented requirements.

### 11. `DrWhax/unfairplay` — no physical iPhone, but Apple Mac enrollment remains central

- URL: https://github.com/DrWhax/unfairplay
- Status: active in late 2026.
- Capability: recovers a private FairPlay model from an enrolled Mac and uses it to decrypt personalized iOS IPAs; later snapshots can be transferred privately to Linux/macOS for decryption.
- Dependency: a native Mac App Store enrollment and a matching lawfully acquired app/installation. No physical iPhone is required, but a real Mac/Apple-controlled enrollment is.
- Execution: decryption only.

**Assessment — FACT:** “physical iPhone required” is too strong in the macOS-enrollment scenario. **FACT:** “no Apple hardware or enrollment secret required” is not established. **INFERENCE:** this distinction matters for picasso: a Mac enrollment cannot be treated as evidence that Qualcomm picasso can independently mint or use native iOS FairPlay state.

### 12. Kağan Işıldak “pure emulation” claim — interesting but not yet reproducible

- URLs: public LinkedIn/X mirrors, e.g. https://www.linkedin.com/posts/kaganisildak_the-greatest-trick-fairplay-ever-pulled-was-activity-7509879626148741120-H2iH and secondary summary https://onejailbreak.com/blog/fairplay-ipa-decrypt-works-without-a-physical-iphone/
- Date: September 2026.
- Claim: FairPlay/key generation and full IPA decryption without a physical iPhone; earlier versions used an emulated FairPlay device in vphone, later no longer needed even that.
- Public artifacts found: strong statements and a demo reference, but no complete reproducible source implementation/test vectors in the repositories examined.
- Related fact: `kaganisildak/vphone-linux` does implement a software/emulated SEP environment sufficient for local boot/storage behavior, but local key generation inside an emulated SEP is not the same as Apple accepting a manufacturing-backed activation/attestation chain.

**Assessment — UNKNOWN:** the claim may be true in a research setting and is directionally consistent with the later ipatool emulation work. It is not yet strong enough to revise the report's conclusion about end-to-end execution without Apple-controlled secrets.

## Cross-cutting analysis

### Does the new evidence revise “download free is still commerce + license server-side”?

**No. It strengthens that conclusion.** `ipatool` does not merely fetch a static IPA object. It authenticates an account, obtains or verifies a license, and receives personalized download/license metadata. Its own error model distinguishes missing license (`license is required`), expired/sign-in/device-verification failures, and download response validation. Free apps require a zero-price license transaction; paid downloads require pre-existing ownership; IAP is outside this path.

### Does the new evidence revise “real Apple device identity/certificates are required”?

**Yes, but only narrowly.** The strongest correct statement is now:

- **FACT:** some Apple store/developer-service protocol families can be completed from non-Apple hosts using software-provisioned client identities, valid account credentials, and Apple proprietary client logic. Evidence: current `ipatool`, SideStore/anisette infrastructure, and AltStore's Windows/macOS host behavior.
- **UNKNOWN/endpoint-specific:** which exact endpoints require which strength of attestation today, and how often Apple changes that policy.
- **INFERENCE:** iPhone-native activation, media-account sign-in, purchase, FairPlay keybag issuance, and runtime execution should not be assumed equivalent to macOS/Windows developer-service authentication. The client personality matters.
- **FACT:** no public evidence reviewed here shows a native iOS App Store client on Qualcomm/non-Apple hardware completing activation-backed sign-in, license acquisition, encrypted download, install, and FairPlay launch.

Therefore, earlier wording should be revised from a categorical hardware requirement to a **trust-chain/protocol-family requirement**. The blocker is not simply “no Apple silicon anywhere”; it is that picasso lacks a legitimate Apple-accepted activation/enrollment path for the identity it presents, and lacks demonstrated FairPlay/keybag runtime integration.

### Is download without Apple hardware the same as execution?

**No.** Four separate boundaries remain:

1. **License/download issuance** — PC clients demonstrate this is sometimes possible.
2. **Package possession** — encrypted IPA possession alone is almost useless for execution.
3. **Decryption/key availability** — public offline decryptors show decryption can happen off-device after an enrollment/account credential exists, but not that picasso can mint that credential independently.
4. **Runtime acceptance** — even decrypted code must satisfy local codesigning/AMFI/entitlement and app-specific receipt/server validation. Conversely, patching local policy does not create a valid Apple license chain.

### What does this imply for picasso?

- **INFERENCE:** A PC-side downloader could be useful only as a controlled comparative artifact source if the project lawfully owns the app and stays within legal/ethical boundaries. It would not prove native App Store functionality.
- **INFERENCE:** The most meaningful picasso milestones remain unchanged: anonymous storefront/catalog behavior, account sign-in boundary, free-license acquisition boundary, install pipeline, then launch/FairPlay evidence. A successful encrypted download through an external PC client would skip the very server/native-client interaction picasso needs to measure.
- **INFERENCE:** HakiOS evidence supports the existing picasso hypothesis that local storefront progress can mask the real failure. Once local deadlock/UI issues are fixed, the hard questions are server authentication/token acceptance and FairPlay runtime state.
- **UNKNOWN:** whether Apple's current iOS-native endpoints would accept any software-provisioned anisette/FairPlay proof from picasso. PC-client success does not answer this.

## Bottom-line classification of the viral claim

**If the claim is “someone can download App Store IPAs on Linux/Windows”:** **FACT, current but fragile**, with valid Apple Account and license entitlement; output is encrypted.

**If the claim is “someone can obtain a free App Store license without an iPhone”:** **FACT for PC-client flows**, subject to Apple server policy and account eligibility; not proof of native iOS feasibility.

**If the claim is “someone can buy paid apps or IAP without Apple commerce/device checks”:** **no supporting evidence found**; upstream ipatool explicitly does not support paid purchase and does not handle IAP.

**If the claim is “downloaded IPAs are usable decrypted apps”:** **false for ipatool itself**; they remain encrypted. Separate decryptors can decrypt offline only after obtaining an enrollment/account credential under the documented workflows.

**If the claim is “native App Store/Apple ID/iMessage now work on Xiaomi/Android XNU ports”:** **unsupported by primary evidence reviewed**. Social posts exist, but project source/docs still describe activation, attestation, FairPlay, and service failures. No reproducible public evidence of end-to-end native commerce was found.

**If the claim is “FairPlay never requires Apple hardware secrets”:** **UNKNOWN and currently overstated**. Public evidence shows more software/emulation flexibility than older assumptions: current `ipatool` can already decrypt the separate macOS Store `.pkg` container path through emulated Apple client code, and iOS IPA decryptors can work offline after credential bootstrap. However, every reproducible **iOS IPA executable** decryption workflow examined still starts from Apple-controlled enrollment state or a secret documented as minted on Apple hardware; the pure-emulation end-to-end iOS claim is not yet publicly reproducible.

## Primary sources consulted

1. `majd/ipatool` repository and source: https://github.com/majd/ipatool
2. `ipatool` release/issue evidence: https://github.com/majd/ipatool/releases, https://github.com/majd/ipatool/issues/642, https://github.com/majd/ipatool/issues/648, https://github.com/majd/ipatool/issues/357, https://github.com/majd/ipatool/issues/437, https://github.com/majd/ipatool/issues/522
3. `Sorvigolova/ipatool`: https://github.com/Sorvigolova/ipatool
4. `Kosthi/ipatool-rs`: https://github.com/Kosthi/ipatool-rs
5. `NyaMisty/ipatool-py`: https://github.com/NyaMisty/ipatool-py
6. AltStore: https://github.com/altstoreio/AltStore, https://faq.altstore.io/altstore-classic/how-to-install-altstore-windows, https://github.com/altstoreio/AltStore/pull/1834
7. SideStore anisette documentation/server: https://docs.sidestore.io/docs/advanced/anisette, https://github.com/SideStore/omnisette-server
8. HakiOS repository/docs/source: https://github.com/oosexgang/hakios-xnu-kernel, https://hackios-web.vercel.app/en/docs/comparison
9. vphone evidence: https://github.com/Lakr233/vphone-cli/discussions/175, https://github.com/Lakr233/vphone-cli/issues/393, https://github.com/kaganisildak/vphone-linux
10. Dark Wire Labs vphone app workflow: https://www.darkwirelabs.com/articles/from-app-store-to-virtual-iphone-with-vphone/
11. `EthanArbuckle/fairplay-decrypt`: https://github.com/EthanArbuckle/fairplay-decrypt
12. `londek/ipadecrypt`: https://github.com/londek/ipadecrypt
13. `DrWhax/unfairplay`: https://github.com/DrWhax/unfairplay
14. Kağan Işıldak pure-emulation claim and secondary coverage: https://www.linkedin.com/posts/kaganisildak_the-greatest-trick-fairplay-ever-pulled-was-activity-7509879626148741120-H2iH, https://onejailbreak.com/blog/fairplay-ipa-decrypt-works-without-a-physical-iphone/
