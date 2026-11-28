# Follow-up: public “iServices working” claims và cập nhật kế hoạch thí nghiệm picasso

Ngày: 2026-11-27  
Phạm vi: research-only follow-up của `picasso-gap-prior-art-experiment-plan.md`. Không boot/fastboot/thiết bị, không sửa kernel/driver/image, không hướng dẫn bypass activation/DRM/server validation, không dùng identity/credential của người khác. Tài liệu này chỉ phân loại bằng chứng public và rút ra observation rẻ nhất cho picasso.

## 1. Kết luận điều hành của follow-up

1. **FACT — claim Reddit gần nhất không phải là proof.** Post r/hackios “Apple ID” (2026-11-23) chỉ nói: “If you got Apple ID working on your port, then how? … I saw someone in hakios forum do it”. Comment trong thread suy đoán có thể là “hackintosh as a bridge”; không có video/log/repro trong thread. URL: https://www.reddit.com/r/hackios/comments/1y3n4g9/apple_id/
2. **FACT — claim mạnh nhất thuộc về HakiOS, nhưng chỉ là Apple ID authentication partial, không phải iCloud/iMessage/App Store working.** Kênh Telegram chính thức của dự án viết ngày 2026-11-03: “2FA works, GrandSlam tokens are saved, and apple id accounts now stay active … icloud and app store still have some walls left”. URL: https://t.me/oosexgangdevs/163
3. **FACT — repo HakiOS hiện có artifacts nghiên cứu Apple ID/App Store rất đáng chú ý**, nhưng phần lớn là interposition/instrumentation trong daemon và một số phần làm thay đổi trust semantics local. Các comment trong source tự mô tả: một token GrandSlam không ghi được vào keychain passcode-protection class khiến `akd` global-signout; mobileactivation có thể rơi vào trạng thái local “Activated” không có record/certificate; App Store Mescal/SAP signing có thể bị delegate sang host chạy engine kiểu ipatool. Đây là FACT về nội dung artifact, không phải FACT đã chứng minh server acceptance.
4. **INFERENCE — nếu claim HakiOS đúng, nó làm suy yếu giả định tuyệt đối “không SEP ⇒ Apple ID password auth impossible”.** Nó không làm suy yếu mô hình cứng cho activation/iMessage/App Store license, vì artifact của chính dự án vẫn mô tả FairPlay/Mescal/account/catalog/token là các wall riêng và iCloud/App Store chưa xong.
5. **FACT — Open Mapple có claim native iOS trên realme 8i với “App Store browsing”**, nhưng không claim Apple ID/iCloud/iMessage activation; hơn nữa source build của dự án vẫn seed local activation state, chọn dev-fused/Hactivation inputs, disable `fairplayd.H2`, và dùng identity placeholder. Do đó “App Store browsing” nếu đúng chỉ là evidence cho unauthenticated/partial catalog path, không phải evidence device được Apple activate hay download/license working.
6. **FACT — không tìm thấy public evidence đủ mạnh cho category 5 đầy đủ** (native iOS/XNU trên non-Apple ARM hardware với iCloud + iMessage + App Store activation đều được Apple server chấp nhận, không Mac/iPhone/host làm thay). Strongest evidence hiện chỉ đạt mức: native iOS/XNU boot thật + một claim Apple ID 2FA/GrandSlam partial chưa independent-reproduced.
7. **INFERENCE — kết luận ban đầu của picasso vẫn đúng về chiến lược đo từng bậc**, nhưng blocker model cần chỉnh: keychain/AKS là testable blocker cụ thể thay vì wall tuyệt đối; activation local phải bị loại khỏi evidence server acceptance; App Store nên tách “bag/catalog browsing” khỏi “apiToken/sign-in/download/license”.

## 2. Cách đọc FACT / INFERENCE / UNKNOWN trong follow-up này

- **FACT**: nguồn public/repo nói hoặc chứa điều đó; nếu chỉ là tác giả tự claim thì FACT giới hạn ở “claim/artifact tồn tại”, không nâng thành sự thật runtime.
- **INFERENCE**: suy luận từ nhiều FACT; luôn ghi mức transfer sang picasso.
- **UNKNOWN**: chưa có proof đủ mạnh; đặc biệt “server acceptance” không được suy ra từ UI spinner, màn hình welcome, hoặc một lời claim.

## 3. Phân loại claim theo category bắt buộc

| Claim / source | Date | Hardware / OS | Exact service shown or claimed | Proof strength / server acceptance | Apple device/Mac/host behind scenes? | Reproducibility | Category |
|---|---:|---|---|---|---|---|---|
| Reddit r/hackios “Apple ID” — https://www.reddit.com/r/hackios/comments/1y3n4g9/apple_id/ | 2026-11-23 | unspecified community ports | secondhand “someone in hakios forum” got Apple ID working | **No proof in thread**; comments speculate Hackintosh bridge or donor-device secrets | Unknown; one commenter says Samsung S20 project may use a Hackintosh bridge, but this is unverified gossip | None in thread | **6** (claim/demonstration without proof), not evidence |
| HakiOS Telegram — https://t.me/oosexgangdevs/163 | 2026-11-03 | POCO X5 Pro 5G (`redwood`, Snapdragon 778G), iOS 16.5 port | Apple ID 2FA, GrandSlam tokens persisted, account remains active; explicitly says iCloud/App Store still walled | **Strongest category-5-adjacent public claim**, but still self-report only. The Telegram post itself is text-only (no attached video/log artifacts in the public embed) and no independent repro was found. Implies GrandSlam server accepted password/2FA if true | For Apple ID claim no Mac is claimed. App Store research separately delegates Mescal signing to a host emulation service; activation research is local/hactivation, not server activation | Public repo has relevant artifacts, but docs/status conflict and no independent reproduction found | **5-partial** for native Apple ID auth claim; not proof of full iServices |
| HakiOS source artifacts — https://github.com/oosexgang/hakios-xnu-kernel/tree/common/components/apple-id and commit `9523bf622cae860c2ecac7f29a1fe117939494cd` | artifacts merged 2026-11-14/16 | same project; both first-generation iOS 16.5 and Darwin 26/27 research | keychain/GrandSlam instrumentation; activation state; App Store bag/token/signing experiments | Source narrative says sign-in completes after handling one keychain store failure. Commit message says iOS 27 App Store fetched `bag.xml` twice with HTTP 200 (~57–58 KB) but never even created the storefront-token task — local construction, not server rejection | `inject_mescal.m` explicitly uses a host `sapd` inspired by ipatool for signatures; this contaminates any “native” App Store success if enabled | Source is public and inspectable; runtime reproduction requires full project and is not independently verified | Mostly **5-partial research artifacts**; App Store signing path is hybrid **4+5** |
| HakiOS official FAQ/guide — https://hackios-web.vercel.app/en/faq and https://hackios-web.vercel.app/en/guide | checked 2026-11-27 | POCO X5 Pro 5G/QEMU | FAQ still says Apple ID/App Store cannot be used; activation/Apple ID/iCloud/App Store “not a goal” | Official docs contradict or lag the Telegram progress claim; therefore do not treat the Telegram claim as shipped stable capability | N/A | Public build exists, but no documented supported iServices workflow | **5 native port, services negative/unknown** |
| Open Mapple Reddit release claim — https://www.reddit.com/r/hackios/comments/1xzh8pi/almost_everything_fixed_on_a_mediatek_phone/ | 2026-11-18 | realme 8i (`spaced`), MediaTek Helio G96/MT6781, iOS 16.7.16 | claims Safari, **App Store browsing**, Sileo/custom IPA installs; no claim of Apple ID/iCloud/iMessage working | No granular proof of server acceptance. If browsing truly rendered server catalog, that is evidence only for unauthenticated catalog/bag path, not account/license/download | Post says no Mac required to assemble, not that no Apple-service assist exists; project build uses local hactivation/dev-fused inputs and disables `fairplayd.H2` | Public org exists: https://github.com/open-mapple/manifest ; release/manifest infrastructure exists, but no independent reproduction found | **5 native port with unproven partial service claim** |
| Open Mapple follow-up — https://www.reddit.com/r/hackios/comments/1y6uffi/open_mapple_almost_everything_fixed_on_mediatek/ and https://open-mapple.pages.dev/ | 2026-11-27 | realme 8i, claimed iOS 18.7.10 | device features, cellular data/calls/SMS; no Apple ID/iCloud/iMessage/App Store account claim | No services proof at all in this post | N/A | claimed “release 2” pending | **5 native port, iServices not evidenced** |
| ios-sweet — https://github.com/dipa-studio/ios-sweet | first home-screen claim 2026-10-18; checked 2026-11-27 | Redmi Note 10 Pro (`sweet`, Snapdragon 732G), iPhone X iOS 16.7.16 userland | native boot/home screen/Settings; README says no App Store, no Apple ID | **Negative evidence**: real native port exists but services absent; activation is local Hactivation with “No Apple servers involved” | No Mac needed for boot; no service assist | Public repo and documentation | **5 native port without iServices** |
| UniXNU — https://github.com/UniXNU/UniXNU/ and https://unixnu.com/concepts/security | checked 2026-11-27 | Xiaomi Pad 6S Pro (`sheng`, Snapdragon 8 Gen 2), iPadOS 17/27 lineage | native iPadOS boot, GPU, app installation hooks | No public evidence of Apple ID/iCloud/iMessage/App Store server activation; user app install is local sideload/signature repair, not App Store proof | No Apple service assist claimed | Public project/docs | **5 native port without iServices evidence** |
| Corellium — https://support.corellium.com/devices/ios and https://support.corellium.com/troubleshooting-faqs/general-faqs | current docs checked 2026-11-27 | commercial virtual iPhones/iPads | root/jailbroken virtual iOS for security research | Official docs explicitly say no Apple services, no iCloud login, no App Store, no iMessage/push | Apple-device-like virtual platform controlled by Corellium; not a native phone port | Commercial reproducible platform | **3** |
| qemu-t8030 — https://github.com/TrungNguyen1909/qemu-t8030 and eShard writeup https://www.eshard.com/blog/emulating-ios-14-with-qemu | project 2021+, archived | QEMU iPhone 11/T8030 emulation | boot/restore/research shell experiments | No evidence of Apple ID/iCloud/iMessage/App Store activation; keybag/SEP missing already breaks local pieces such as lockdownd key storage | Host emulator; not Apple hardware | Public but incomplete/archived | **2/3 emulation research**, not category 5 |
| Xcode iOS Simulator — retired Apple doc https://developer.apple.com/library/archive/documentation/IDEs/Conceptual/iOS_Simulator_Guide/TestingontheiOSSimulator/TestingontheiOSSimulator.html | legacy doc | macOS-hosted official simulator | Apple ID/iCloud sign-in for CloudKit testing | Server acceptance real in an Apple-controlled simulated environment; not native iOS on non-Apple hardware | Entire environment is Apple-controlled macOS/Xcode | Reproducible on macOS | **2** |
| Hackintosh/OpenCore iServices — https://dortania.github.io/OpenCore-Post-Install/universal/iservices.html | maintained guide | x86/x86_64 macOS on PC | iMessage/FaceTime/iCloud often work after identity/account troubleshooting | Real-world evidence that server trust/account history matters for macOS clients | No iPhone required necessarily, but macOS SMBIOS identity model is not iOS SEP/activation | Widely reproduced but fragile/account-dependent | **1** |
| Beeper Mini — https://blog.beeper.com/2023/12/05/how-beeper-mini-works/ ; Ars https://arstechnica.com/gadgets/2023/12/beeper-mini-on-android-claims-to-have-reverse-engineered-imessage-compatibility/ ; Apple response https://www.theverge.com/2023/12/9/23995150/beeper-imessage-android-apple-statement | launched 2023-12-05; blocked days later; mostly ended 2024-01 | Android app on normal phones | real iMessage send/receive, initially no Mac relay/no Apple ID required | **Strong historical proof of server acceptance** for a reverse-engineered protocol client; Apple then blocked techniques it described as fake credentials | Initially no Mac relay; later workarounds depended on Macs/jailbroken iPhones and were abandoned | Was reproducible at scale briefly; not durable | **4**, not iOS native |
| PyPush — https://github.com/JJTech0130/pypush and https://jjtech.dev/reverse-engineering/imessage-overview-original/ | 2023+ | Python on PC | reverse-engineered APNs/iMessage proof-of-concept lineage | Shows protocol layers: push certificate, GrandSlam/PET, IDS auth/cert/registration. It does not show native iOS daemons working on non-Apple hardware | May require device identifiers; current README says rewrite unstable | Public code, but unstable/rewritten | **4** |
| OpenBubbles — https://openbubbles.app/docs/openbubbles_hosted.html and https://openbubbles.app/quickstart.html | docs/current; hosted overview 2025-04-15 | Android client | iMessage/FaceTime functionality claims | Explicitly says activation sends hardware identifiers and validation data generated with genuine Apple hardware; validation is time-limited and registration renews | **Yes — genuine Mac/iPhone hardware or hosted iDevice is central** | Reproducible as a service/client but dependent on Apple hardware identity | **4**, and strong evidence for a hardware-validation gate |
| ipatool — https://github.com/majd/ipatool/ and release v2.8.0 notes | current | macOS/Linux/Windows/iOS CLI | App Store search/auth/download of owned apps | **Strong practical evidence App Store server protocol can be satisfied outside iOS**, but by a PC client using Apple-account state and Apple signing code/emulation | No iPhone needed; uses emulated Apple signing components/machine identity rather than native iOS daemons | Actively used/open source | **4** |
| pyicloud — https://github.com/timlaing/pyicloud and older https://github.com/picklepete/pyicloud/ | current fork 2024+ | Python on PC | iCloud web-service data access after username/password/2FA | Proves some iCloud web APIs accept non-iOS clients; does not prove device registration, push, iMessage, App Store license, or native iOS activation | No Apple device required for web account access in many flows | Public library | **4** |
| Project Sandcastle — https://projectsandcastle.org/status and Ars 2020-03-05 | 2020 | Android on iPhone 7/7+ | reverse direction: Android on Apple hardware | Irrelevant to iOS services on non-Apple hardware; useful only as evidence cross-porting is possible | Uses Apple hardware | Public beta/historical | reverse case, not category 5 |
| iEMU — https://www.theiphonewiki.com/wiki/IEmu and Kickstarter cancellation coverage | 2011 | proposed QEMU iOS emulation | promised emulator, cancelled | No working public product; later related commercial virtualization lineage does not prove services | N/A | none | **6** historical failed/hoax-adjacent claim |
| Generic “iOS on Android APK/launcher” videos/posts | perennial | Android launchers/themes | cosmetic iOS UI | No server acceptance; often stop before activation/login or are simply launchers/remote streams | Sometimes a real iPhone/Mac is streamed or emulated offscreen | Not reproducible as iOS | **6** |

## 4. Strongest concrete evidence for category 5

### 4.1 What is actually strongest

**Strongest:** HakiOS Apple ID partial claim + public artifacts.

FACT chain:

- Native non-Apple iOS/XNU boot itself is plausible and independently corroborated by multiple public ports (HakiOS, ios-sweet, UniXNU, Open Mapple).
- HakiOS publicly claims Apple ID 2FA/GrandSlam persistence on iOS 16.5 on Snapdragon hardware.
- The Telegram post itself is text-only; later public source contains a coherent explanation of one specific local failure: a GrandSlam token is put in a keychain protection class requiring passcode/SEP semantics; failed persistence makes `akd` sign the account back out. The artifact changes local keychain handling so sign-in can complete.
- The same source base treats activation and App Store as separate unsolved/hard problems. One commit says App Store bag requests succeeded with HTTP 200 but the storefront-token request was never even constructed; therefore the observed “Loading” state was still local, not a server refusal.

INFERENCE:

- This is evidence that **Apple ID password/2FA authentication may not absolutely require a physical SEP** in every flow. It is not evidence that Apple accepts the device as a genuine activated iPhone for all services.
- The claim is not strong enough to rewrite the blocker model as “solved”: no independent reproduction, no complete public run log, no video reviewed, and official FAQ still says Apple ID/App Store do not work.

UNKNOWN:

- Whether Apple server truly issued all expected GrandSlam tokens in the claimed run, rather than the UI/account merely appearing active locally; the public Telegram post has no attached video/log evidence.
- Whether the account remains useful for iCloud/Store services after reboot/session expiry.
- Whether Apple has since tightened validation against this environment.

### 4.2 Why Open Mapple is not stronger

FACT: Open Mapple is important because it claims “App Store browsing” on a MediaTek phone while pursuing a cleaner kernel/driver bring-up. But its own build tooling documents local activation seeding/Hactivation and removal of `fairplayd.H2`; its legal text says it contains no activation data or real serials. Therefore:

- “unmodified iOS binaries” does not mean unmodified trust environment;
- “App Store browsing” does not imply Apple ID sign-in, download, license, or server-recognized activation;
- a catalog/page render must be proven by endpoint/status evidence, not by the App Store icon or welcome/loading UI.

INFERENCE: Open Mapple is still useful as a cheap experiment design hint: test **anonymous App Store browsing** before assuming FairPlay/Mescal is the first wall.

### 4.3 What would count as real category-5 proof

A claim should provide all of these, without exposing secrets:

1. boot image/source commit/hash and hardware identity of the non-Apple device;
2. unedited screen recording plus system/runtime log metadata for the complete flow;
3. explicit distinction between local UI state and server response;
4. account state surviving reboot using only the device;
5. service-specific proof:
   - Apple ID: successful 2FA completion and account still active;
   - iCloud: a real server-side object created/read back, e.g. a test note/contact/file, without logging tokens;
   - iMessage: successful IDS registration and an end-to-end message both directions with a control iPhone;
   - App Store: free-app download/install/launch or at least a server-accepted license/download response;
6. declaration of any host proxy, Mac, iPhone, donor identifiers, emulation of Apple signing binaries, or server assist. Any of those makes it hybrid category 4+5, not pure native proof.

No public claim reviewed met this bar for full iCloud/iMessage/App Store.

## 5. Transferability của reverse-engineered clients

### Beeper Mini / PyPush / OpenBubbles

FACT: Beeper Mini proved in December 2023 that a non-iOS client could temporarily speak iMessage with Apple server acceptance. Apple then blocked it. OpenBubbles’ current documentation says activation/renewal requires validation data tied to genuine Apple hardware.

INFERENCE for picasso:

- iMessage should be treated as a **late, hard server-validation target**, not an early test of whether local daemons basically work.
- Even if `identityservicesd`/`imagent` execute locally, APNs registration, IDS registration, device validation data, and account/server risk controls are independent gates.
- The fact that third-party clients sometimes work does not transfer to native iOS daemons on picasso, because those clients can implement only the exact protocol subset they need and may use genuine Apple hardware validation material.

### ipatool / pyicloud

FACT: ipatool demonstrates App Store server interactions from non-iOS environments; pyicloud demonstrates iCloud web API access from Python. Neither runs native iOS daemons on non-Apple hardware.

INFERENCE:

- These projects are useful for understanding endpoint taxonomy and error semantics at a high level.
- They are not evidence that picasso’s `appstored`/`amsaccountsd`/`installd` path will work, because picasso must additionally satisfy local XPC/account/keychain/activation/entitlement constraints.
- Any experiment that delegates signing to ipatool-like host emulation must be labeled **host-assisted**, not native category 5.

## 6. Cập nhật blocker model cho picasso

### G1 — keychain/Data protection/AKS

**Updated INFERENCE:** still a major blocker, but now more specifically testable. HakiOS artifacts suggest the first fatal point may be a particular keychain protection-class write during GrandSlam token persistence, not a total inability to authenticate with Apple ID.

Cheap falsification/confirmation for picasso:

- Before sign-in, record whether legal non-secret keychain test items can be added/read/deleted per protection class at metadata level. Do not log data or keys.
- During one test-account sign-in, capture `akd`/`accountsd` lifecycle plus error domain/code only. A `-25293`/passcode-class-like failure would strongly confirm the HakiOS model on picasso; a network/server error before keychain persistence would falsify “keychain is first blocker”.

Boundary: do not implement a protection-class downgrade or other bypass as part of this research plan. First measure whether stock/native behavior even reaches that point.

### G2 — activation/identity/attestation

**Updated FACT interpretation:** multiple projects use local Hactivation/dev-fused state or seeded activation state. That state is not Apple server activation.

Cheap falsification/confirmation:

- Treat `ActivationState=Activated` as **local-only evidence** unless there is also metadata proving an activation transaction/record accepted by Apple.
- Instrument `mobileactivationd` lifecycle and whether clients asking for activation state/record receive local state, no record, malformed record, or a server-derived artifact. Do not create or inject records.
- Label every picasso marker as `LOCAL-ACTIVATED` vs `SERVER-ACTIVATION-UNKNOWN`; never use the former to claim the latter.

### App Store model

**Updated INFERENCE:** “App Store” is not one blocker. Split it into:

1. process/app launch and local account/bootstrap;
2. anonymous bag/catalog reachability;
3. storefront-token construction/signing;
4. account sign-in/media auth;
5. license/purchase/download;
6. FairPlay-protected install/launch.

Cheap observations borrowed from HakiOS/Open Mapple:

- First measure whether `bag.xml` or equivalent AMS bag endpoint is fetched and what HTTP status/byte count/metadata result occurs. HakiOS found HTTP 200 bag fetches while the token request was never created; if picasso shows the same, the blocker is local request construction, not server trust.
- Separately record whether an `apiToken`-like request is ever constructed. If it is never constructed, do not claim a Mescal/FairPlay server wall yet.
- Test whether anonymous browsing renders any real catalog content. Open Mapple claims this is possible; claim is unproven, but it is cheap to falsify/confirm with screenshots plus network metadata.
- Only after those milestones should FairPlay/Mescal/license errors be interpreted. Do not delegate signing or bypass DRM; host-assisted signing would answer a different research question and contaminate native evidence.

### iMessage/IDS model

**Updated INFERENCE:** unchanged or slightly strengthened as a hard gate. Reverse-client ecosystems now rely on genuine Apple hardware validation in practice. Picasso should not use iMessage activation as the first proof of iServices.

Cheap ordering: Apple ID auth/session → APNs persistent connection → IDS query/registration metadata → email-handle iMessage state. Phone-number/SMS registration remains out of scope because baseband/CommCenter is incomplete.

## 7. Revised minimal experiment insert into the picasso plan

Insert these observation-only milestones before/alongside existing E4–E8. They do not replace the original plan; they sharpen attribution.

| New marker | Exact observation | Confirms | Falsifies / weakens | Notes |
|---|---|---|---|---|
| `KC-PROT-CLASS` | metadata-only keychain probe/observation: which protection-class writes fail and with which OSStatus/domain, without storing secrets | whether picasso hits the same concrete failure class described by HakiOS | the idea that all Apple auth is impossible before SEP emulation | no bypass, no token/key logging |
| `GSA-2FA-UI` | official Apple ID UI advances through password/2FA using the owner’s own test account | Apple credential authentication reached a server-accepted step if completed | keychain-first model if failure occurs before any network/account step | spinner alone is not proof |
| `GSA-TOKEN-PERSIST` | after reboot/sign-in attempt, account remains present and `akd`/`accountsd` do not global-signout; metadata only | token/session persistence path | claim that sign-in is only a transient UI illusion | do not inspect token contents |
| `ACT-LOCAL-ONLY` | activation state source classified as local/hactivation/seeded vs unknown server record | prevents false positives | any temptation to treat local Activated as Apple acceptance | observation only |
| `AMS-BAG-200` | App Store/AMS bag endpoint fetch attempted; status/bytes/timing metadata recorded | network + anonymous Apple endpoint reachability | “server rejects everything immediately” if 200/content received | no payload secrets; bag content is generally config but still minimize logging |
| `AMS-TOKEN-CONSTRUCTED` | storefront-token-like request construction observed, regardless of server result | local AMS path reaches signing boundary | FairPlay-first assumption if never constructed | crucial negative evidence |
| `AMS-CATALOG-RENDER` | real catalog content rendered, not just Welcome/Loading/Retry | anonymous browsing path at least partially works | claim that App Store browsing is impossible without account/FairPlay | Open Mapple makes this cheap to test |
| `HOST-ASSISTED?` | explicit yes/no whether any proxy, Mac, iPhone, donor identity, or emulation host participated | evidence hygiene | accidental hybrid evidence being sold as native | mandatory field in every report |

## 8. Final assessment

**FACT:** There is now real public prior art for native iOS/XNU userlands on non-Apple ARM hardware, and there is a specific self-reported HakiOS claim of Apple ID 2FA/GrandSlam persistence. There is also an unproven Open Mapple claim of App Store browsing.

**INFERENCE:** This new evidence slightly weakens the strongest form of the “no SEP ⇒ no Apple ID authentication” hypothesis, but does **not** materially weaken the larger blocker model for server activation, iMessage/IDS validation, App Store license/download, or FairPlay. The most important correction is evidentiary: local hactivation, a sign-in spinner, a Welcome screen, or even a rendered storefront page must not be counted as Apple server acceptance.

**UNKNOWN:** Whether any reproducible pure-native category-5 Apple ID sign-in exists today. The closest claim is HakiOS, but it remains self-reported and partial. For picasso, the cheapest decisive next observations are `KC-PROT-CLASS`, `GSA-2FA-UI`, `AMS-BAG-200`, and `AMS-TOKEN-CONSTRUCTED`; together they can distinguish local keychain/launch/account construction failures from actual Apple server rejection without crossing activation/DRM/server-validation boundaries.
