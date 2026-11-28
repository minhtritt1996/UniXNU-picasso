# Follow-up: public “got iServices working” claims, software identity objects, và mức cần chỉnh kết luận SEP/manufacturing-chain

Ngày: 2026-11-27  
Liên quan: `device-identity-activation-sep.md`  
Phạm vi: chỉ phân tích tài liệu/source/incident public; không chạy probe đến Apple server, không kiểm chứng bằng tài khoản thật, không hướng dẫn bypass/spoofing, không dùng identity/credential của người khác.

> **Ranh giới an toàn.** Tài liệu này mô tả các claim và đối tượng mật mã ở mức kiến trúc để trả lời câu hỏi “liệu người ta đã làm được chưa?”. Nó cố ý không trình bày quy trình lấy identifier của thiết bị khác, né kiểm tra server, giả mạo attestation, hoặc đăng ký trái phép. Các thuật ngữ như “accepted” chỉ phản ánh bằng chứng public tại một thời điểm; chính sách server Apple có thể thay đổi bất cứ lúc nào.

## 1. Kết luận điều hành của follow-up

1. **Kết luận chính của báo cáo gốc không cần đảo ngược; nó được củng cố, nhưng cần một narrowing rõ về phạm vi.** Không tìm thấy bằng chứng public nào cho thấy một thiết bị non-Apple có thể tự tạo iOS activation chain tương đương manufacturing/SEP: SIK/SCRT → activation UIK/UCRT → BAA/reference-key certificates. Cũng không có claim đáng tin nào về việc emulate Secure Enclave/UID/GID sao cho Apple server chấp nhận như Apple silicon thật. **INFERENCE mạnh từ thiếu vắng bằng chứng + FACT-M/FACT-C dưới đây.**

2. **Tuy nhiên, cần chỉnh một câu quá rộng nếu ai đọc báo cáo gốc hiểu là “mọi object identity đều không thể tạo bằng software”.** Public evidence cho thấy một số object riêng lẻ trong hệ sinh thái macOS/iMessage đã được tái tạo hoặc provision bằng software:
   - anisette/ADI headers từng được tạo bằng Apple client libraries không phải macOS, và server từng chấp nhận trong một số flow; **FACT-C/FACT-M cộng đồng**;
   - macOS-style IDS `validation-data` là blob obfuscation/challenge-response dựa trên hardware identifiers, không phải proof-of-possession của SEP private key; có bằng chứng mạnh về software generation/emulation và bằng chứng 2026 về implementation open-source byte-compatible; **FACT-C mạnh**;
   - `albert.apple.com deviceActivation` từng cấp APNs push certificate cho một legacy desktop/FairPlay identity không chứa hardware secret; **FACT-C mạnh cho quá khứ, UNKNOWN/negative cho hiện tại**.
   
   Những object này **không phải** activation record iOS, UCRT, SCRT, BAA certificate, hay SEP attestation. Vì vậy chúng không san bằng trust boundary của picasso. **INFERENCE mạnh.**

3. **Các “success story” đáng tin nhất hiện nay là đăng ký iMessage theo kiểu macOS, không phải đăng ký một iPhone non-Apple.** OpenBubbles/rustpush và các fork hoạt động theo mô hình lấy một bộ Mac hardware identifiers rồi trình bày client third-party như một macOS device. Ngay cả khi việc generate validation-data diễn ra locally trên Linux/Android, identity được server thấy vẫn là identity Mac đã có provenance Apple hardware. Đây không phải “true non-Apple-device registration” theo nghĩa server tin một thiết bị hoàn toàn mới, non-Apple, với identity riêng hợp lệ. **INFERENCE mạnh.**

4. **Bằng chứng 2026 cho thấy Apple đang siết các đường software-only.** Từ khoảng 2026-10-12/13, các public anisette server dùng Android ADI library bị GrandSlam từ chối `-80045`; phân tích trong issue/PR cho rằng server so khớp platform trong `X-Mme-Client-Info` với platform được encode trong OTP/ADI. Cùng thời kỳ, một issue pypush chưa được trả lời báo `albert` deviceActivation bắt đầu trả `SIGNATURE_VERIFICATION_FAILED` từ đầu 2026-09. Một mình các issue này không chứng minh global permanent policy, nhưng chúng là bằng chứng cộng đồng thời gian gần rằng tolerance của server đang giảm. **FACT-C + UNKNOWN về phạm vi enforce.**

5. **SEP emulation không giải quyết manufacturing trust.** Corellium có protocol-level SEP simulation và một mô hình onsite chạy sepOS/SEPROM đã decrypt, nhưng tài liệu chính thức ghi rõ virtual iOS devices không login iCloud/App Store; OWASP tóm tắt là không có Apple services gồm iMessage/push. Điều này minh họa đúng điểm kiến trúc: chạy được sepOS locally không tạo ra UID/SIK đã nằm trong manufacturing database của Apple. **FACT-C mạnh.**

6. **Claim gần nhất với “someone got it working” trong VM iOS vẫn không phải server-activated identity.** `vphone-cli` hiện là project rất tiến bộ: boot iOS trong Apple's Virtualization.framework/PCC research VM, chạy SEP firmware trong VM, patch local activation và che dấu một số dấu hiệu VM. Nhưng chính docs của project nói guest được “activated without Apple's servers”, thiếu activation-record identity cho online authorization, và evidence download built-in apps không chứng minh Apple Account sign-in hay FairPlay. Thread cũ về “Apple services were working fine” là anecdotal và sau đó regression; không có capture, UCRT, BAA chain hay proof of server acceptance bền vững. **FACT-C mạnh cho negative boundary + FACT-C yếu/anecdotal cho success claim.**

## 2. Cách ghi nhãn trong tài liệu này

- **FACT-A:** tài liệu Apple chính thức.
- **FACT-M:** quan sát/đo lường public trên hệ thống thật, có giới hạn mẫu/thời điểm.
- **FACT-C:** source code, issue tracker, blog, forum, reverse-engineering cộng đồng; không phải cam kết của Apple và có thể hết hạn.
- **INFERENCE:** suy luận từ các fact; ghi mạnh/yếu.
- **UNKNOWN:** chưa đủ bằng chứng public.

Khác với báo cáo gốc, ở đây “server accepted” thường đến từ issue/blog/project notes của third parties, không phải do chúng ta tự capture. Vì vậy nhiều mục là **FACT-C** ngay cả khi nghe như measurement.

## 3. Tách bạch các object bị lẫn trong claim space

| Object | Nó là gì | Có chứa/đòi SEP secret không? | Ý nghĩa với picasso |
|---|---|---:|---|
| Anisette headers (`X-Apple-I-MD*`, OTP/ADT machine data) | device/session fingerprint và anti-fraud/2FA trust metadata cho Apple ID/GSA và một số endpoint | Không. Generated/provisioned qua ADI libraries; không phải SEP attestation | Có thể cần cho account login/risk scoring, nhưng không tạo activation/identity chain |
| macOS-style IDS validation-data / NAC/absinthe blob | challenge-response obfuscated blob gửi trong IDS/iCloud registration | Không có bằng chứng là chứa SEP secret; inputs là serial/board/model/MLB/ROM/disk UUID/platform UUID và server session material | Có thể cần cho IDS registration, nhưng chỉ là một layer; không tương đương UCRT/BAA |
| APNs `DeviceCertificate` từ `albert` legacy activation | certificate cho APNs client identity trong protocol iMessage | Không cần SEP trong legacy desktop flow; private key CSR do client tạo | Hữu ích cho courier/APNs trong third-party client; không phải iOS activation record |
| iOS activation record / UCRT / `DeviceCertificate` trong activation record | kết quả factory activation của thiết bị Apple; gắn UIK/SCRT/manufacturing record | Có, chain gốc nằm trong SEP/manufacturing | Đây là blocker cứng của picasso |
| BAA/reference-key certificate | runtime attestation certificate do Apple cấp, request chứa UIK/SIK/RK public keys; trên iOS key token là SEP | Có, theo Leith/Apple design | Không có public non-Apple substitute |
| SEP/UID/GID emulation | mô phỏng interface SEP hoặc chạy sepOS | Chỉ emulation nếu key không nằm trong manufacturing DB; không phải Apple-provisioned identity | Không tạo server trust ngay cả khi local behavior đúng |

## 4. Ma trận claim/project chính

| # | Claim/project, URL, ngày/trạng thái | Object nó tạo được | Inputs bắt buộc | True non-Apple registration? | Bằng chứng server acceptance hiện có |
|---|---|---|---|---|---|
| 1 | Dadoum `Provision` / `anisette-v3-server` — https://github.com/Dadoum/provision, https://github.com/Dadoum/anisette-v3-server; active qua 2026-11-26 | ADI provisioning state + OTP/anisette headers | Apple ADI/storeservices libraries trích từ client software; random/local device UUID; network provisioning | Không phải device registration; chỉ account-anti-fraud metadata | Rất mạnh trong quá khứ vì nhiều client dùng thành công; issue #61 cho thấy public Android-library identity bị `-80045` từ ~2026-10-12/13. Trạng thái hiện tại **UNKNOWN/phần lớn negative** |
| 2 | SideStore `omnisette-server` — https://github.com/SideStore/omnisette-server; last repo commit observed 2026-04-17 | Tương tự anisette server | Tương tự | Không | Lịch sử dùng trong SideStore/AltStore ecosystem; chịu cùng platform-binding regression nếu dùng Android ADI |
| 3 | legacy `JJTech0130/pypush` — https://github.com/JJTech0130/pypush; blog/paper 2023–2025 | APNs push cert, IDS/iMessage client protocol, validation-data qua emulation | legacy FairPlay identity; Mac-like hardware property plist/serial data; Apple obfuscated validation binary emulation | Historically “yes” ở nghĩa client Android/Linux xuất hiện như macOS; không phải non-Apple identity mới tin cậy | Từng hoạt động và chứng minh protocol; bị Apple block/đổi risk từ 2023, current rewrite không phục vụ iMessage đầy đủ. Historical/dead for claim hiện nay |
| 4 | OpenBubbles `rustpush` — https://github.com/OpenBubbles/rustpush; active, commit quan sát 2026-10-12 | APNs activation, GSA/IDS auth, macOS-style registration, iMessage/FaceTime pieces | bộ Mac hardware identifiers export từ Mac; Apple account; closed validation-data/ADI components trong shipped builds | Không theo nghĩa identity non-Apple mới: server thấy/persona là Mac hardware identity | Operational evidence mạnh từ userbase/docs/issue và open-madrid capture rằng reference register đạt status 0; exact server policy không public |
| 5 | `OpenBubbles/Mac-Hardware-Info` — https://github.com/OpenBubbles/Mac-Hardware-Info; last commit observed 2025-04-19 | Không tạo validation-data; export machine identifiers | chạy trên macOS/IORegistry của một Mac | Không | Chính nó không gọi Apple server. Nó là provenance boundary: Mac vẫn tham gia ở input identity |
| 6 | Beeper Mini 2023 — https://blog.beeper.com/2023/12/05/how-beeper-mini-works/ | iMessage end-to-end client + registration trên Android | ban đầu registration data từ fleet Mac/sau đó per-user Mac registration data | Không phải durable non-Apple identity; Apple chỉ cần block shared registration data | Beeper xác nhận từng hoạt động; Apple blocked trong vài ngày/tuần; workaround yêu cầu Mac. Strong historical proof + negative current |
| 7 | beeper `mac-registration-provider` — https://github.com/beeper/mac-registration-provider; archived; last commit 2025-01-08 | validation/registration data generated bằng macOS private implementation | chạy trên macOS; gọi vào binary/framework của Apple với version-specific offsets | Không | Từng được dùng trong workaround; macOS 26/PAC issues reported. Derived/provisioned through real macOS, không phải independent software proof |
| 8 | lrhodin upstream `corten-matrix` / closed `cleanroom-registration` — upstream private/removed; public fork https://github.com/Bijan-A/corten-matrix commit observed 2026-09-25 | Claim: pure-Rust NAC validation-data + ClearADI cho Linux binaries | hardware key/identifiers exported once from a Mac | Không rõ; nếu đúng vẫn là macOS persona từ identifiers Mac | Upstream ships Linux binaries nhưng code closed; public fork cannot build Linux path. Operational claim moderate, audit impossible |
| 9 | fenleon `open-madrid` — https://github.com/fenleon/open-madrid; last commit 2026-10-17 | Open Kotlin implementation của courier/IDS/ADI/NAC validation-stamp | Mac hardware identity export; real FairPlay identity must be staged by user; Apple account | Chưa chứng minh durable end-to-end non-Apple registration | Mixed/contradictory: project claims mint byte-exact và một revision nói “live registration green”; revisions sau ghi own register trả 6004 và “no implementation available … can confirm a registration”. Strong proof về algorithm, weak/negative proof về reproducible acceptance |
| 10 | `Lakr233/vphone-cli` — https://github.com/Lakr233/vphone-cli; active qua 2026-11-26; plus older services discussion https://github.com/Lakr233/vphone-cli/discussions/175 | Boot/run virtual iPhone; local activation bypass/patching; built-in app restoration downloads in some configs | Apple Silicon host, Apple's Virtualization.framework/PCC cloudOS, patched boot chain/SEP/device tree | Không: docs chính project nói guest được “activated without Apple's servers”; local VM identity/SEP không phải manufacturing activation chain | Mixed negative: sign-in thường tắt/không test; docs nói built-in app restoration không chứng minh Apple Account sign-in hay third-party FairPlay; một user cũ nói services từng “working fine” rồi không còn. Không có evidence server-issued UCRT/BAA |
| 11 | Corellium virtual iOS — https://support.corellium.com/devices/ios, https://support.corellium.com/device-settings/sep | SEP simulation/model locally | decrypted sepOS/SEPROM nếu onsite; vẫn không có Apple manufacturing identity | Không | Official docs: no iCloud login/App Store; OWASP summary: no Apple services including iMessage/push. Strong negative evidence |
| 12 | Hackintosh/Dortania — https://dortania.github.io/OpenCore-Post-Install/universal/iservices.html | macOS SMBIOS identity suitable for macOS iServices | serial/MLB/ROM/SystemUUID etc and macOS runtime | Không phải iOS device registration; là macOS persona trên x86 hardware | Long-standing community evidence some Hackintoshes access iMessage/App Store, but unstable/risk-scored. Proves macOS consumer validation historically không yêu cầu SEP attestation, không transfer sang iOS |
| 13 | demoe520 comment in open-madrid issue #1 — https://github.com/fenleon/open-madrid/issues/1; 2026-10-28 | Claim: iMessage registration + send/receive qua “iPad endpoint” | Claim: “hardware information from an iPhone or iPad”; không công bố method/object/proof | Nếu đúng vẫn là reuse hardware information của Apple device, không phải identity non-Apple mới | Chỉ là một comment không kèm code/capture; repo public duy nhất của account là empty. Unverified anecdote, không thể dùng để revise hard conclusion |

## 5. Anisette/ADI: software identity, không phải SEP attestation

### 5.1 Những gì đã được chứng minh

- **FACT-C:** `Provision`/`anisette-v3-server`/`omnisette-server` implement server-side generation của anisette headers bằng cách load/emulate Apple proprietary client libraries (`libCoreADI`/`libstoreservicescore`) lấy từ client software, thường là Apple Music Android APK. Server provisioning tạo persistent machine state; OTP/headers được derive local từ state đó.
- **FACT-C:** object được tạo gồm headers như `X-Apple-I-MD`, `X-Apple-I-MD-M`, `X-Apple-I-MD-LU`, `X-Apple-I-MD-RINFO` và machine identifiers. Không có Secure Enclave key, UID/GID, SIK, UCRT hay BAA cert nào tham gia.
- **FACT-C:** các public server từng advertise identity kiểu Mac (`MacBookPro13,2`/`macOS`) dù thực tế OTP đến từ Android ADI library. Việc này từng được nhiều downstream client sử dụng thành công; do đó có bằng chứng mạnh rằng server từng chấp nhận mismatch này trong một số flow.

### 5.2 Regression 2026 quan trọng

- **FACT-C:** issue https://github.com/Dadoum/anisette-v3-server/issues/61 mở 2026-10-13 báo rằng từ khoảng 2026-10-12/13 GrandSlam (`gsa.apple.com`) trả `-80045` trong SRP init với headers từ nhiều public anisette server.
- **FACT-C:** PR https://github.com/Dadoum/anisette-v3-server/pull/62 và comments của maintainer/contributors giải thích rằng Apple có vẻ so khớp platform trong `X-Mme-Client-Info` với platform encode trong ADI OTP. Một số test cộng đồng cho thấy matching macOS/macOS hoặc Windows/Windows đi xa hơn, còn mismatch hoặc Android-as-desktop bị reject/403.
- **UNKNOWN:** không đủ bằng chứng để khẳng định exact global policy, rollback risk, hay acceptance hiện tại cho từng endpoint. Một phần test chỉ đạt “wrong credentials” ở SRP init, chưa chứng minh login thành công.
- **INFERENCE mạnh:** anisette là một software anti-fraud/device fingerprint layer. Ngay cả khi software-only generation đạt server acceptance tại một thời điểm, nó không phải cryptographic hardware attestation. Do đó nó không làm suy yếu kết luận về manufacturing/SEP chain của iOS activation.

## 6. Validation-data/NAC: software-compatible nhưng không phải “fabricate any device”

### 6.1 Cryptographic object và provenance

- **FACT-C:** `validation-data` trong IDS registration là blob 517 byte trong các capture 2026 của open-madrid/OpenBubbles lineage. Nó được xây quanh machine identifiers như product name, serial, platform UUID, root disk UUID, board ID, OS build, ROM/MLB và các `_enc` variants trong một số export formats.
- **FACT-C:** các generation path public gồm:
  1. chạy `AAAbsintheContext`/Apple framework trên macOS thật;
  2. emulate obfuscated Apple binary bằng Unicorn và feed identifiers;
  3. relay/fetch blob từ Mac/jailbroken iPhone;
  4. implementation clean-room software mới trong open-madrid;
  5. closed-source `OpenAbsinthe`/ClearADI/native-NAC crates trong OpenBubbles/corten lineage.
- **FACT-C:** không có source nào trong các path trên cho thấy blob là signature bằng SEP private key hay chứa proof-of-possession của UID/GID/SIK. Nó là proprietary/obfuscated proof-of-environment/challenge-response, không phải hardware attestation theo nghĩa BAA.
- **INFERENCE mạnh:** vì vậy việc “tạo validation-data bằng software” không mâu thuẫn với kết luận SEP là blocker cho iOS activation/BAA. Đây là hai layer khác nhau.

### 6.2 OpenBubbles/rustpush — strongest current operational evidence, nhưng vẫn phụ thuộc Mac provenance

- **FACT-C:** OpenBubbles/rustpush vẫn active vào 2026-10; `test.rs`/docs/issue trong hệ sinh thái chỉ người dùng tới `Mac-Hardware-Info` hoặc registration data từ Mac để có `HardwareConfig`/validation-data.
- **FACT-C:** `Mac-Hardware-Info` là macOS app export machine identifiers. open-madrid ghi nhận helper hiện tại chỉ đọc identifiers qua IORegistry/sysctl và client thực hiện validation exchange locally; điều này giảm dependency vào private Apple framework nhưng không loại bỏ dependency vào Mac hardware identifiers.
- **FACT-C:** open-madrid phân tích binary/reference OpenBubbles và ghi reference register có status 0 sau khi renew; đây là bằng chứng gián tiếp nhưng khá chi tiết rằng Apple server vẫn chấp nhận registration của reference implementation tại thời điểm capture.
- **FACT-C:** nhiều phần validation/ADI của OpenBubbles vẫn closed-source hoặc extracted binary modules; issue https://github.com/OpenBubbles/rustpush/issues/18 cho thấy người ngoài khó tái hiện vì các `_enc` fields và Albert activation/hardware config không đầy đủ.
- **INFERENCE mạnh:** đây là bằng chứng tốt nhất rằng một client không phải app Messages của Apple có thể duy trì iMessage registration trên non-macOS OS. Nhưng đây là **macOS-persona registration dùng identifiers có provenance từ Mac**, không phải server chấp nhận một identity hoàn toàn synthetic/non-Apple như một class thiết bị mới.

### 6.3 corten/upstream clean-room claim

- **FACT-C:** upstream `lrhodin/corten-matrix` không còn public; public fork `Bijan-A/corten-matrix` nói rõ upstream Linux binaries cần `cleanroom-registration` (`open-absinthe/native-nac-rust` + `remote-clearadi`) nhưng crates này closed-source và không vendored.
- **FACT-C:** trong public fork, feature `native-nac-rust` chỉ là no-op placeholder để Cargo resolve; build public macOS-only dùng native `AAAbsintheContext`.
- **UNKNOWN:** không thể audit hay xác minh độc lập implementation pure-Rust của upstream. Claim có thể đúng, nhưng không đủ để kết luận reproducible public state.
- **INFERENCE:** ngay cả khi đúng, inputs vẫn là hardware key/identifiers export từ Mac; vì vậy không phải synthetic manufacturing identity.

### 6.4 open-madrid — strongest public algorithmic evidence, mixed acceptance evidence

`open-madrid` là case quan trọng nhất vì nó cố gắng public toàn bộ implementation.

- **FACT-C:** repo https://github.com/fenleon/open-madrid chứa Kotlin implementation cho NAC mint/sign/merge/request blob, ClearADI, GSA, Albert activation, IDS register; commit cuối quan sát 2026-10-17. Spec revision history nói clean-room mint ra 517-byte stamp byte-exact từ inputs.
- **FACT-C:** rev 47 nói Kotlin mint reproduce một accepted genuine stamp byte-for-byte từ recovered inputs; đây là bằng chứng mạnh rằng format không chứa secret không thể tái tạo ngoài Apple binary.
- **FACT-C mâu thuẫn quan trọng:** rev 26 (2026-10-02→04) nói “live registration green end-to-end”; nhưng rev 48–52 (2026-10-16) ghi own machine/full register trả `6004 = ActionRetryWithNewAbsintheContext`, delegate token stale gây `6008`, và rev 50 nói không implementation nào available để confirm registration. README lại claim “full registration chain” verified.
- **INFERENCE mạnh:** cách đọc thận trọng là open-madrid chứng minh **tính software-reproducible của validation stamp**, nhưng chưa chứng minh reproducible end-to-end registration vào thời điểm cuối. Chính sự khó khăn này củng cố quan điểm server acceptance phụ thuộc nhiều hơn một blob đúng bytes: freshness, TLS fingerprint, replay/session state, account/risk/device state và exact request catalog đều quan trọng.
- **UNKNOWN:** không biết 6004 là server policy thay đổi, lỗi implementation còn lại, hay transient account/device state. Không nên dùng nó để tuyên bố tuyệt đối “không bao giờ được” hay “đã làm được”.

### 6.5 Có thể tạo với identifiers fabricated không?

- **FACT-C:** june.cat paper/post (2025-04-19) và lineage Hackintosh/pypush nói serial validity/risk-score/account age ảnh hưởng acceptance; một số fields không cần khớp hoàn hảo trong một số thời điểm, nhưng invalid serial có thể fail với “customer code”.
- **FACT-C:** Hackintosh evidence chứng minh macOS iServices từng chạy trên non-Apple hardware với SMBIOS values; tuy nhiên người duy trì OpenCore từng nhấn mạnh validity detection không tuyến tính và thay đổi theo thời gian/attempts/region.
- **UNKNOWN:** không có bằng chứng public đáng tin rằng 2026 Apple chấp nhận validation-data với identifiers hoàn toàn fabricated, không tương ứng hardware Apple thật, ở scale/reproducible. Các claim thành công đáng tin đều quay về identifiers của Apple hardware.
- **INFERENCE mạnh:** validation-data là proof-of-knowledge/proof-of-possession của một Mac identity profile hợp lệ, không phải proof of physical possession; nó không tạo mới trust root.

### 6.6 Claim gần nhất với iPhone/iPad-persona registration: open-madrid issue #1

- **FACT-C:** ngày 2026-10-28, account `demoe520` comment trong https://github.com/fenleon/open-madrid/issues/1 rằng họ “got registration and send/receive working” bằng cách dùng “hardware information from an iPhone or iPad”, và rằng “Validation ANI and the rest” đi qua “iPad endpoint”.
- **FACT-C:** comment không kèm source, binary, capture, server response, mô tả object, hay tái hiện được. Tại thời điểm research, repository public duy nhất của account đó (`demoe520/code`) là empty. Không thấy maintainer xác nhận trong thread.
- **INFERENCE:** đây là claim gần nhất với một iOS/iPadOS-persona registration thay vì macOS-persona. Nếu đúng, nó có thể nghĩa là IDS validation endpoint cho iPad cũng chủ yếu kiểm tra identifiers/risk/request correctness chứ không bắt buộc proof-of-possession trực tiếp của SEP private key trong validation-data. Nhưng đó chỉ là khả năng; không đủ evidence để nâng thành fact.
- **INFERENCE mạnh:** ngay cả nếu đúng nguyên văn, input vẫn là “hardware information from an iPhone or iPad” — tức identity của Apple hardware thật — chứ không phải một non-Apple device identity mới. Nó cũng không nói gì về factory activation, UCRT, BAA, Activation Lock, App Store hay iCloud tổng quát.
- **UNKNOWN:** “Validation ANI” và “iPad endpoint” không được định nghĩa trong comment; không biết người viết ám chỉ ADI/anisette, NAC validation-data, endpoint validation theo device class, hay một relay/proxy trên thiết bị thật.

## 7. Albert activation/APNs push certificates: legacy acceptance thật, nhưng hẹp và đang chết

- **FACT-C:** `albert.apple.com deviceActivation` trong pypush/rustpush là legacy FairPlay activation endpoint. Client tạo RSA key/CSR, kèm một hoặc nhiều community-shared static FairPlay private key/certificate chains có nguồn desktop/iTunes lineage; response cấp `DeviceCertificate` cho APNs/courier. rustpush hiện dùng `device_class=MacOS` với serial/product type của Mac persona; pypush rewrite theo issue #108 vẫn có path `device_class=Windows`.
- **FACT-C:** open-madrid rev 17 ghi các copies public về cơ bản là cùng một community identity và expired leaf vẫn từng được accept; rev 43/44 nói real pair accepted on-device nhưng chain sau đó stall ở `409 ICLOUD_UNSUPPORTED_DEVICE`.
- **FACT-C:** pypush rewrite (commit observed 2026-03-15) vẫn implement/test APNs activation/connect; nhưng issue https://github.com/JJTech0130/pypush/issues/108 (2026-11-20, chưa thấy maintainer answer trong research này) báo từ đầu 2026-09 `deviceActivation` trả `SIGNATURE_VERIFICATION_FAILED` với bundled Windows chain. Theo reporter, cùng setup còn hoạt động 2026-08-28; removing/bogus-signing FairPlay fields cũng trả cùng lỗi, còn các `device_class` khác (`iPhone`, `Mac`, `MacOS`, `iPad`, ...) trả “Device Unknown” trước signature check.
- **UNKNOWN:** không thể xác nhận regression này là global, endpoint-specific, chain-specific, hay do implementation drift. Issue đơn lẻ không phải measurement rộng.
- **INFERENCE mạnh:** trong quá khứ Apple đã serve non-Apple desktop clients nên endpoint này không đòi Apple hardware identity. Nhưng object thu được chỉ là legacy APNs push certificate trong một context hẹp; nó không phải iOS activation record, không chứa UCRT/AccountToken/FairPlayKeyData theo đúng chain, và không chứng minh non-Apple device có thể factory activate như iPhone.

## 8. BAA/SEP/activation record: không tìm thấy claim đáng tin nào phá vỡ blocker

- **FACT-M:** Leith 2026 (https://www.scss.tcd.ie/doug.leith/pubs/iphone_identifiers.pdf) mô tả BAA request chứa `UIKPub` bằng public key của activation UCRT, `SIKPub`, và `RKCertificationPub`; keychain references có token `com.apple.setoken:aks`, tức AppleKeyStore/SEP token. Certificates issued có thể embed serial/UDID/ECID/IMEI/MEID/SEID/MAC addresses.
- **FACT-A:** Apple Platform Security mô tả hardware attestation dựa trên manufacturing-collected SIK/SCRT và activation UIK/UCRT; báo cáo gốc đã trích nguồn này.
- **FACT-C:** trong anisette provisioning desktop/mobile third-party, người ta quan sát các header như `X-Apple-Baa-E`, `X-Apple-Baa-Avail` và chuỗi lỗi DeviceCheck/BAA được gửi thay vì một BAA certificate trong một số request. Semantics exact của từng header không được Apple công bố; vì vậy chỉ nên suy ra thận trọng rằng client đang báo trạng thái/error/availability của BAA. **INFERENCE:** việc các flow này từng đi tiếp là evidence rằng một số legacy/consumer endpoint từng tolerate absence/failure của BAA cho anisette, không phải evidence rằng BAA không quan trọng ở các endpoint khác.
- **UNKNOWN:** exact matrix endpoint nào hard-require BAA vào 2026 vẫn không public.
- **Kết quả search:** không tìm thấy project public nào claim — chứ đừng nói chứng minh — rằng nó generate valid BAA attestation/reference-key certificate, activation UCRT, hoặc SIK/SCRT chain trên non-Apple hardware và được Apple server chấp nhận. Các dự án nghiêm túc đều dừng ở anisette/validation-data/IDS registration.
- **INFERENCE rất mạnh:** BAA/activation chain vẫn là hard boundary. Software-generated validation-data hay anisette không làm thay đổi boundary này.

## 9. SEP emulation, Corellium, QEMU/Apple-silicon virtualization

- **FACT-C:** Corellium tài liệu hai mức SEP: protocol-level software simulation và onsite SEP model có thể boot decrypted SEPOS/SEPROM. Đây là bằng chứng rằng một phần semantics local của SEP có thể emulate/model cho research.
- **FACT-C:** cùng tài liệu Corellium ghi virtual iOS devices không hỗ trợ iCloud login/App Store; OWASP MASTG tóm tắt “No Apple Services” bao gồm iMessage/push. Đây là negative evidence trực tiếp từ implementation emulation mạnh nhất public.
- **INFERENCE mạnh:** ngay cả chạy đúng sepOS trong emulator cũng không tạo server trust vì manufacturing identity không tồn tại trong Apple database. SEP không chỉ là code; nó là code + keys + manufacturing provenance.
- **FACT-C:** vphone-cli ở trạng thái 2026-11 phức tạp hơn một QEMU/Corellium emulation note: nó boot iOS bằng Apple's Virtualization.framework và PCC/cloudOS research VM trên Apple Silicon; boot chain, kernel, SEP và device tree của guest đến từ cloudOS (`vresearch101ap`/`vphone600ap`), trong khi userland/model presentation có thể đến từ IPSW iPhone/iPad. VM có SEP storage riêng; templates/clones chia sẻ SEP root secret trừ khi tạo machine riêng, và clone nhận ECID/UDID/MAC mới locally.
- **FACT-C:** experimental patches của vphone-cli cố gắng làm một số local service “think the device is not a VM” (ví dụ đổi/ẩn dấu hiệu `hv_vmm_present`, rewrite device-tree identity). Đây là thay đổi local representation, không phải cryptographic attestation mới.
- **FACT-C quan trọng:** chính research notes của project nói một guest có thể được “activated without Apple's servers”; khi một free personal-team provisioning profile cần online authorization “signed with the activation record's identity”, guest thiếu nó và log `online-auth-agent: Failed to copy activation record`. Project xử lý case local app trust bằng thay đổi local ReleaseType/internal behavior, không phải bằng cách nhận activation record server-signed.
- **FACT-C:** notes `installd_and_store_download_repair.md` ghi một số built-in Apple app placeholders như Maps/Freeform download/register/launch được sau khi restore store jobs, nhưng chính document nhấn mạnh evidence này **không** establish successful Apple Account sign-in hay third-party FairPlay authorization. Các device bring-up notes thường chạy với Apple Account services off và nói sign-in not tested.
- **FACT-C:** thread cũ https://github.com/Lakr233/vphone-cli/discussions/175 chứa một anecdote “Apple services were working fine” rồi regression trên cả SuperTart/vphone-cli; không có capture hoặc object-level evidence. HN thread về vphone-cli cũng trỏ lại discussion này như trạng thái không hỗ trợ.
- **INFERENCE mạnh:** vphone-cli là evidence mạnh cho việc boot/run/patch iOS research VM, nhưng đồng thời là negative evidence cho trust boundary: ngay cả khi chạy SEP firmware trong Apple's own virtualization stack và che dấu VM locally, activation record server-signed vẫn vắng. Nó không cung cấp counterexample cho manufacturing/SEP blocker.
- **UNKNOWN:** có thể một số user từng sign-in được một subset service trong VM trước khi Apple thay đổi risk policy. Không có capture nên không biết object nào server chấp nhận.

## 10. Hackintosh: cái nó chứng minh và cái nó không chứng minh

- **FACT-C:** Hackintosh iServices evidence là thật ở mức cộng đồng: macOS client trên x86 non-Apple hardware đã có thể dùng iMessage/App Store trong nhiều cấu hình/thời điểm nếu identity hợp lệ và account/risk không bị gate.
- **INFERENCE mạnh:** điều này chứng minh consumer iServices trên macOS **không yêu cầu SEP hardware attestation theo cách iOS attestation làm**; nếu không, Hackintosh sẽ không bao giờ hoạt động. Nó cũng phù hợp với việc validation-data không phải SEP proof.
- **INFERENCE mạnh:** nó không transfer sang iOS ARM64 vì iOS device activation gắn với ECID/UDID/SIK/UIK và activation record của device class iPhone/iPad; không có SMBIOS/NVRAM layer tương đương trong trust chain. Apple silicon macOS có LocalPolicy/OIK/UIK/BAA riêng, khác cơ chế Hackintosh SMBIOS.
- **UNKNOWN:** chính sách hiện tại đối với Hackintosh/VM identifiers thay đổi liên tục; không dùng được như predictor cho picasso.

## 11. Trả lời trực tiếp claim “someone on Reddit got these services working”

Không xác định được một Reddit URL cụ thể trong task input; các nguồn public gần nhất là forum/GitHub/HN và community writeups. Phân loại các khả năng:

1. **Nếu claim là OpenBubbles/rustpush trên Android/Linux:** có nền tảng thật, vẫn có operational evidence mạnh. Nhưng đó là **iMessage/FaceTime protocol registration dưới macOS persona**, cần Mac hardware identifiers hoặc real Apple-device relay tùy path. Nó không phải iOS activation trên non-Apple hardware và không đòi/cung cấp SEP attestation.
2. **Nếu claim là Beeper Mini/pypush:** đúng trong lịch sử 2023–2024 ở mức proof-of-concept/thương mại ngắn hạn; Apple đã block/shared registration data và các workaround đáng tin đều quay về Mac. Trạng thái hiện tại không phải software-only durable.
3. **Nếu claim là anisette server/Apple ID login:** đúng là software-only anisette từng hoạt động; nhưng object này không phải device registration và 2026 đã có platform-consistency crackdown.
4. **Nếu claim là vphone/SuperTart/Corellium iOS VM:** cần tách “boot chạy được/được local activation” khỏi “Apple server cấp identity”. vphone-cli là engineering rất tiến bộ và có thể download một số built-in app placeholders trong cấu hình riêng, nhưng chính docs xác nhận guest activated without Apple's servers và không chứng minh Apple Account sign-in/FairPlay; Corellium officially no Apple services. Không có bằng chứng activation/BAA/SEP chain server-issued.
5. **Nếu claim là “random/fabricated serial đủ để đăng ký non-Apple device”:** không có bằng chứng reproducible đáng tin vào 2026. Các path thành công đáng tin dùng identifiers của Apple hardware thật; server risk scoring/replay/freshness/TLS/request exactness đóng vai trò lớn.

## 12. Kết luận gốc cần sửa thế nào?

### Không cần sửa

- Hard blocker: legitimate factory activation, Activation Lock, Apple Pay, Managed Device Attestation/App Attest, BAA-backed flows.
- Không có bằng chứng public về non-Apple SEP/UID/GID/SIK manufacturing-equivalent identity.
- Không có bằng chứng public về iOS non-Apple hardware được Apple server cấp activation chain tương đương iPhone.

### Cần narrow/clarify

Câu khái quát “Apple server kiểm tra hardware-backed provenance” nên được hiểu là **theo từng layer/endpoint**, không phải mọi object identity đều là hardware attestation:

- anisette và macOS validation-data là proprietary software/device-environment proofs, không phải SEP proof;
- một số legacy endpoint từng chấp nhận absence/mismatch của hardware-backed identity vì Apple hỗ trợ desktop/Android clients;
- IDS registration macOS-style có thể được thực hiện từ non-macOS OS nếu có Mac identifiers, nhưng đó là reuse/persona của một Apple-hardware identity, không phải synthetic trust root.

### Cập nhật định hướng cho picasso

Đối với picasso, thứ tự suy luận vẫn là:

1. Không có Apple manufacturing record cho SM7250/picasso.
2. Không có SEP/SIK/SCRT nên không có activation UIK/UCRT hợp lệ theo chain.
3. Không có UCRT/SIK nên không thể tạo BAA/reference-key cert hợp lệ.
4. Ngay cả nếu tái tạo được anisette/validation-data/APNs push certificate bằng software, đó chỉ là một số object trong consumer-service protocols; nó không biến picasso thành activated iPhone trong hệ thống Apple.
5. Do đó bằng chứng mới **không làm mềm hard blocker**; nó chỉ giải thích vì sao một số Reddit/forum claim có thể đúng ở mức “iMessage client hoạt động trên Android/Linux” nhưng vẫn không liên quan trực tiếp tới iOS activation trên picasso.

## 13. Câu hỏi còn mở cập nhật

1. Exact current acceptance của OpenBubbles/rustpush sau các thay đổi 2026-10/11 là gì? Có bằng chứng userbase nhưng không có server matrix public. **UNKNOWN.**
2. `SIGNATURE_VERIFICATION_FAILED` trong pypush issue #108 là global policy change hay chain/implementation-specific? **UNKNOWN.**
3. open-madrid có cuối cùng đạt reproducible register status 0 sau rev 51 không? README nói verified nhưng revision notes cuối vẫn mâu thuẫn. **UNKNOWN.**
4. Server phân biệt identifiers “real Mac” như thế nào: serial validity database, manufacturing recency, risk score, account signals, hay chỉ consistency heuristics? **UNKNOWN.**
5. Endpoint nào trong iCloud/App Store/IDS/FaceTime consumer flows hard-require BAA trên iOS 16.7.16 hiện nay? **UNKNOWN; cần controlled measurement hợp pháp trên thiết bị sở hữu.**

## 14. Nguồn chính của follow-up

### Project/source repositories

- Dadoum Provision — https://github.com/Dadoum/provision
- Dadoum anisette-v3-server — https://github.com/Dadoum/anisette-v3-server
- anisette `-80045` issue — https://github.com/Dadoum/anisette-v3-server/issues/61
- platform-consistency PR — https://github.com/Dadoum/anisette-v3-server/pull/62
- SideStore omnisette-server — https://github.com/SideStore/omnisette-server
- JJTech pypush — https://github.com/JJTech0130/pypush
- pypush Albert regression issue — https://github.com/JJTech0130/pypush/issues/108
- OpenBubbles rustpush — https://github.com/OpenBubbles/rustpush
- rustpush reproducibility/hardware config issue — https://github.com/OpenBubbles/rustpush/issues/18
- OpenBubbles Mac-Hardware-Info — https://github.com/OpenBubbles/Mac-Hardware-Info
- fenleon open-madrid — https://github.com/fenleon/open-madrid
- open-madrid protocol spec — https://github.com/fenleon/open-madrid/blob/main/docs/imessage-protocol-spec.md
- Bijan-A corten-matrix public fork — https://github.com/Bijan-A/corten-matrix
- beeper mac-registration-provider — https://github.com/beeper/mac-registration-provider
- beeper imessage — https://github.com/beeper/imessage

### Blogs/papers/forums

- Beeper, “How Beeper Mini Works”, 2023-12-05 — https://blog.beeper.com/2023/12/05/how-beeper-mini-works/
- Ars Technica on Beeper Mini initial launch — https://arstechnica.com/gadgets/2023/12/beeper-mini-on-android-claims-to-have-reverse-engineered-imessage-compatibility/
- iMore summary of Mac-required workaround, 2023-12-20 — https://www.imore.com/apps/messaging-apps/beeper-mini-brings-imessage-to-android-again-but-its-workaround-requires-a-mac-and-is-missing-a-huge-feature-its-fans-loved
- june.cat iMessage security paper/post, 2025-04-19 — https://june.cat/post/8
- Mudita forum OpenBubbles user report, 2025-06-07 — https://forum.mudita.com/t/imessage-is-working-perfectly-on-kompakt/9313
- vphone-cli Apple services discussion — https://github.com/Lakr233/vphone-cli/discussions/175
- vphone-cli activation/ReleaseType evidence trong binary patch comparison — https://github.com/Lakr233/vphone-cli/blob/main/Research/0_binary_patch_comparison.md
- vphone-cli built-in app restoration note — https://github.com/Lakr233/vphone-cli/blob/main/Research/Guest/installd_and_store_download_repair.md
- vphone-cli shared SEP/root-secret và template semantics — https://github.com/Lakr233/vphone-cli/blob/main/Documents/en/storage/templates.md
- HN vphone-cli discussion — https://news.ycombinator.com/item?id=49486248

### Emulation/attestation references

- Corellium iOS limitations — https://support.corellium.com/devices/ios
- Corellium SEP simulation/model — https://support.corellium.com/device-settings/sep
- OWASP MASTG Corellium summary — https://mas.owasp.org/MASTG/tools/generic/MASTG-TOOL-0108/
- Leith 2026 device identifiers report — https://www.scss.tcd.ie/doug.leith/pubs/iphone_identifiers.pdf
- Dortania iServices/Hackintosh context — https://dortania.github.io/OpenCore-Post-Install/universal/iservices.html

## Kết luận cuối của follow-up

Claim-space public không cho thấy ai đã vượt qua hard boundary của picasso. Bằng chứng mạnh nhất cho thấy các third-party client có thể nói protocol iMessage và có thể tái tạo một số object software như anisette/validation-data/legacy push certificate; nhưng những thành công bền nhất đều mượn identity của Apple hardware/macOS persona, không tạo một non-Apple device identity mới trong trust chain. Ngược lại, không có bằng chứng nào về iOS activation record/UCRT/BAA/SEP-equivalent attestation trên non-Apple hardware. Vì vậy kết luận đúng hơn là: **một số iService protocol objects có thể software-reproducible ở tầng consumer macOS compatibility, nhưng manufacturing/SEP chain của iOS activation vẫn là blocker cứng và bằng chứng 2026 cho thấy Apple đang siết thêm các đường software-only.**
