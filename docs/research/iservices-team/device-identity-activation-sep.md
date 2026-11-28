# Device identity, activation, Secure Enclave và trust boundary cho iServices trên `picasso`

Ngày: 2026-11-27  
Phạm vi: iOS/iPadOS ARM64, đặc biệt userland iPhone10,3/iOS 16.7.16 đang được UniXNU-picasso-kd439 sử dụng; có phân biệt macOS/Hackintosh khi cần.  
Mục tiêu: phân tích kiến trúc và trust boundary; **không** cung cấp cách vượt Activation Lock, né kiểm tra server, giả mạo serial/UDID/attestation, lấy credential, hoặc can thiệp thiết bị không sở hữu.

> **Ranh giới an toàn.** Tài liệu này chỉ nêu kiến trúc, bằng chứng public và checklist quan sát hợp pháp trên phần cứng/tài khoản thuộc sở hữu người thí nghiệm; nó không phải tư vấn pháp lý. Khi một nguồn cộng đồng có chứa hướng dẫn nhạy cảm, nó chỉ được dùng làm bằng chứng về hiện tượng, không được trình bày lại như hướng dẫn thực hiện.

## Mục lục

1. [Kết luận điều hành](#1-kết-luận-điều-hành)
2. [Cách ghi nhãn bằng chứng](#2-cách-ghi-nhãn-bằng-chứng)
3. [Bản đồ trust boundary](#3-bản-đồ-trust-boundary)
4. [Các thành phần device identity](#4-các-thành-phần-device-identity)
5. [Secure Enclave/SEP: public biết gì](#5-secure-enclave-sep-public-biết-gì)
6. [Activation flow trên iOS](#6-activation-flow-trên-ios)
7. [Valid activated device versus cryptographic attestation](#7-valid-activated-device-versus-cryptographic-attestation)
8. [Ma trận identity/trust element](#8-ma-trận-identitytrust-element)
9. [Tác động lên picasso theo từng iService](#9-tác-động-lên-picasso-theo-từng-iservice)
10. [Cách quan sát hợp pháp và phân biệt lỗi](#10-cách-quan-sát-hợp-pháp-và-phân-biệt-lỗi)
11. [Checklist thí nghiệm an toàn](#11-checklist-thí-nghiệm-an-toàn)
12. [Câu hỏi còn mở](#12-câu-hỏi-còn-mở)
13. [Nguồn và điều nguồn chứng minh](#13-nguồn-và-điều-nguồn-chứng-minh)

---

## 1. Kết luận điều hành

1. **Blocker quyết định không phải “thiếu một serial hợp lệ”, mà là không có chain hardware identity do Apple manufacturing tạo ra:** SIK trong Secure Enclave → SCRT do Apple cấp từ public key thu thập lúc manufacturing → UIK/UCRT khi activation → per-service reference key/BAA certificate khi chạy. Chain này được Apple mô tả chính thức cho attestation và được nghiên cứu traffic public quan sát trên iOS 16/18. Trên `picasso` không có Secure Enclave Apple, không có SIK/SCRT thật, không có manufacturing record Apple cho SM7250; do đó không có cách nào để tự tạo một chain có cùng ý nghĩa trust với Apple server. **FACT-A + FACT-M + INFERENCE mạnh.**

2. **Factory activation hiện đại là một giao dịch cryptographic attestation, không chỉ là nhận một plist.** Bằng chứng public cho thấy `mobileactivationd`/MobileActivation gửi activation info có FairPlay proof và chứng nhận các Secure Enclave key; server trả activation record chứa `DeviceCertificate`, `UniqueDeviceCertificate` (UCRT), `AccountToken` và FairPlay key data. **FACT-M**, phù hợp với tài liệu Apple về activation certificate và attestation chain. **FACT-A.**

3. **Không có bằng chứng public rằng mọi request của mọi iService đều bắt buộc attestation.** Có bằng chứng rõ ràng về BAA certificates/signatures trong provisioning GrandSlam, Private Relay token activation, Key Transparency và một số daemon hệ thống; nhưng “được gửi” không đồng nghĩa “server luôn hard-fail nếu thiếu”. Chính sách server có thể thay đổi theo risk, endpoint, thời điểm và loại tài khoản. Vì vậy phải ghi **UNKNOWN** cho mức enforce của sign-in iCloud/App Store/iMessage/FaceTime thông thường thay vì phỏng đoán.

4. **`picasso` hiện không chỉ thiếu server-trusted identity mà còn không có đúng local security semantics.** Repo đang dùng NativeAES software-keys-only, AppleKeyStore compatibility stub, unprotected developer Data; chính README ghi “no hardware keybag or password protection”, NativeAES ghi không emulate UID/GID/SEP. Điều này có thể giúp boot/compat, nhưng không tương đương Keychain/Data Protection trên Apple silicon. **FACT-R.**

5. **Apple Pay là hard blocker rõ nhất**, vì Apple Pay dùng Secure Element chứng nhận EMV/Java Card cho payment credential và Secure Enclave cho user authentication/secure intent; `picasso` không có cả hai theo đúng trust chain Apple. **FACT-A + INFERENCE mạnh.**

6. **MLB/ROM/SystemUUID/SystemSerialNumber/SystemProductName chủ yếu là bài toán macOS/Hackintosh SMBIOS**, không phải chain activation chính của iOS ARM64. Chúng không nên được đưa vào mô hình picasso/iOS như thể tương đương UDID/ECID/SIK/UIK. Các hướng dẫn Hackintosh là bằng chứng cộng đồng cho thấy Apple có kiểm tra động/phức tạp trên macOS iServices, nhưng không phải tài liệu chính thức và không thể suy ra chính sách server iOS. **FACT-C + UNKNOWN.**

---

## 2. Cách ghi nhãn bằng chứng

- **FACT-A**: phát biểu trực tiếp trong tài liệu Apple chính thức.
- **FACT-M**: quan sát/đo lường public trên thiết bị thật; có thể giới hạn theo model/version và do tác giả nêu limitation.
- **FACT-C**: tài liệu/tool cộng đồng hoặc reverse engineering; hữu ích nhưng không phải cam kết của Apple.
- **FACT-R**: bằng chứng đọc trực tiếp trong repo UniXNU-picasso-kd439.
- **INFERENCE**: suy luận logic từ FACT; nêu rõ mức mạnh/yếu.
- **UNKNOWN**: chưa có bằng chứng public đủ mạnh; không phỏng đoán.

### Hạn chế nguồn quan trọng

- Tài liệu Apple Platform Security là authoritative về thiết kế, nhưng không tiết lộ chính sách enforce server cho từng consumer iService.
- Leith 2026 đo trên một iPhone 8 iOS 16.7.11, activation capture trên iPhone SE 2/iOS 18.5; rất gần và liên quan nhưng không phải chính xác tuyệt đối cho iPhone10,3/iOS 16.7.16 hoặc mọi model. Báo cáo cũng nêu một số payload opaque và việc activation của handset chính không được capture trực tiếp.
- Nguồn Hackintosh là kinh nghiệm cộng đồng; chính người duy trì OpenCore từng nhấn mạnh cơ chế validity detection “not linear”, thay đổi theo thời gian, attempts, region và không thể biết chắc vì “we are not Apple” [S17]. Không dùng nguồn này như hướng dẫn giả mạo.

---

## 3. Bản đồ trust boundary

### 3.1 Boundary trên thiết bị Apple thật

```text
Apple manufacturing database / activation & attestation servers
       ^                               ^
       | SCRT/SIK manufacturing record | activation record/UCRT/BAA issuance
       |                               |
Secure Enclave (SIK, UIK, RK/reference keys, UID/GID, PKA, sepOS,
anti-replay/secure storage, passcode/biometric/keybag operations)
       ^  mailbox/OOI/shared-buffer boundary; private keys không rời SEP
       |
Application Processor: XNU/IOKit AppleKeyStore/AppleSEP* drivers
       ^
       |
securityd/keybagd/mobileactivationd/adid/akd/itunesstored/IDS/APNs daemons
       ^
       |
TLS + Apple service-specific signatures/certificates đến Apple servers
```

**FACT-A:** Secure Enclave là subsystem riêng, isolated khỏi Application Processor; nó có Boot ROM, sepOS, protected memory, TRNG, AES Engine, PKA, secure nonvolatile storage/anti-replay. UID/GID là hardware keys không đọc được qua JTAG/debug; hardware keys derived từ UID/GID không lộ ngay cả cho sepOS [S1].

**FACT-A quan trọng cho server trust:** PKA hỗ trợ OS-bound keys dùng UID và hash sepOS; Apple nói các key này được dùng để “verify the sepOS version when making requests to certain Apple services” [S1]. Apple không nói “certain services” là những service nào → phạm vi áp dụng là **UNKNOWN**.

**FACT-C bổ sung:** reverse engineering Asahi Linux mô tả giao tiếp AP↔SEP qua mailbox/out-of-order input-output buffers; điều này minh họa implementation boundary nhưng không thay thế tài liệu Apple về trust chain [S23].

### 3.2 Boundary trên picasso hiện tại

```text
Qualcomm SM7250 + UEFI/Silicium + UniXNU kernel + iPhone10,3 userland
       |
       |-- Không Apple Secure Enclave/sepOS/PKA/UID/GID/secure storage
       |-- Không Apple manufacturing record cho SM7250
       |-- NativeAES: AES-CBC software keys only; không emulate UID/GID/SEP [R4]
       |-- AppleKeyStoreState: compatibility stubs/RFC3394 software wrap;
       |   hardware_protection=0; no keybag/password protection [R1][R2][R3]
       |-- ADT unique-chip-id/chip-id: seed cho IOPlatformUUID,
       |   không phải Apple silicon identity [R5]
```

**INFERENCE mạnh:** Qualcomm TrustZone/QSEE hoặc crypto accelerator trên SM7250, nếu có thể dùng, vẫn không phải Apple SEP vì: (i) không chạy sepOS Apple được Apple ký/cá nhân hóa; (ii) không có UID/GID theo định nghĩa Apple; (iii) không có SIK được Apple thu thập khi manufacturing; (iv) không nằm trong activation/manufacturing record của Apple. Nó có thể cải thiện local key protection nếu được thiết kế lại, nhưng không tạo ra server-trusted Apple identity.

---

## 4. Các thành phần device identity

### 4.1 UDID

- **FACT-A:** Managed Device Attestation gọi UDID là “unique hardware ID”; trên Mac nó khớp provisioning UDID [S3].
- **FACT-M:** trên iPhone 8/iOS 16.7.11, Leith xác nhận UDID 40 hex là SHA-1 của serial number + ECID decimal + Wi-Fi MAC + Bluetooth MAC; nó là fixed hardware identifier và xuất hiện dưới ít nhất 9 tên trong traffic. Paper cũng quan sát trong Cryptex1 Image4 manifest một 16-byte UDID property tạo từ chip identifier + ECID và gọi đây là UDID format của newer iPhones; không đủ bằng chứng trong nguồn này để khái quát hóa exact textual encoding cho mọi model [S13].
- **FACT-M:** UDID được gửi trong activation, GrandSlam/App Store anisette provisioning và nhiều request Apple ID/App Store/iCloud/IDS [S13].
- **FACT-R:** `picasso` ADT có `/chosen/unique-chip-id` và `/chosen/chip-id` chỉ để XNU publish `IOPlatformUUID`/tránh gethostuuid block; comment trong generator nói rõ là “software identity seeds, not Apple silicon IDs” [R5].

**Phân biệt quan trọng:** một chuỗi có hình thức giống UDID không phải là UDID server-trusted nếu các input serial/ECID/MAC không thuộc manufacturing record Apple hoặc không nằm trong attestation chain.

### 4.2 ECID / ChipID / BoardID / ProductType

- **FACT-A:** Apple glossary định nghĩa ECID là 64-bit identifier unique cho processor trong iPhone/iPad, dùng trong personalization và không được xem là secret [S15].
- **FACT-A:** personalized software signature chứa ECID và chỉ dùng được cho CPU cụ thể; đây là cơ chế update/restore/signing, không phải device activation [S15][S16].
- **FACT-M:** activation request chứa `UniqueChipID` (ECID), `ChipID`, `BoardId`, `ProductType`; BAA request quan sát được gửi ECID/chip identifier/serial/UDID trong `RKProperties` hoặc headers. 9/10 BAA request trong capture còn mang `Image4Manifest` và `Cryptex1Image4Manifest`; manifest đầu chứa ECID, manifest sau chứa 16-byte UDID property từ chip identifier + ECID. Hardware attestation bên trong vẫn là blob opaque chưa decode đầy đủ [S13].
- **FACT-A:** attestation server xác minh ECID/ChipID và hardware component identifiers với manufacturing records; không khớp thì không tạo attestation [S2].

Trên `picasso`, `board.toml` chọn userland iPhone10,3 (`d22ap`, chip id `0x8015`, board id `0x06`) nhưng phần cứng thật là SM7250. **INFERENCE mạnh:** ngay cả nếu userland tự report giá trị iPhone10,3, các measurement/attestation chain sẽ không chứng minh được đó là Apple D22 silicon; self-report không có giá trị trust.

### 4.3 Serial number

- **FACT-M:** serial number xuất hiện trong activation request, BAA certificate extension và nhiều request dưới các tên như `X-Apple-I-SRL-NO`, `sn`, `serialNumber` [S13].
- **FACT-A:** attestation server verify identifiers với manufacturing records; serial có thể nằm trong Managed Device Attestation leaf certificate [S2][S3].
- **FACT-M:** các giá trị protected MobileGestalt như serial, ECID, IMEI, MAC chỉ trả cho Apple binaries có private entitlement phù hợp; điều này bảo vệ privacy/integrity local, nhưng không biến self-report thành proof cho server [S13].

### 4.4 IMEI/MEID/ICCID/IMSI, baseband và carrier identity

- **FACT-M:** activation request có thể chứa IMEI, MEID, baseband serial, SIM status; AccountToken có thể chứa ICCID/IMSI nếu có SIM. Thiết bị no-SIM trong capture vẫn activation thành công, nhưng đây chỉ là một case iPhone SE 2/iOS 18.5, không phải quy tắc universal [S13].
- **FACT-A:** Apple support nói activation Wi‑Fi+Cellular có thể thất bại vì SIM/eSIM unsupported hoặc activation server unavailable; Apple cũng có flow xác nhận phone number/billing information ở Mỹ cho một số activation [S7][S8].
- **FACT-R:** board hiện disable `com.apple.CommCenter`, `CommCenterMobileHelper`, `CommCenterRootHelper` trong offline launch policy [R6]. Do đó carrier/baseband path trên picasso hiện không hoạt động như iPhone thật.

**UNKNOWN:** mức bắt buộc của SIM/carrier cho factory activation của một model/account/region cụ thể trên iOS 16.7.16 vào 2026.

### 4.5 SEID và Secure Element

- **FACT-M:** SEID xuất hiện trong extension của UCRT và một số BAA/Private Relay certificates. Trong activation-request capture của Leith, trường SEID không nằm trong danh sách identifiers được gửi trực tiếp. Paper cũng không loại trừ khả năng các opaque attestation blobs mang identifier này ở dạng encrypted/encoded [S13].
- **FACT-A:** Secure Element là chip Java Card chứng nhận EMVCo/Common Criteria cho Apple Pay payment credentials; nó khác Secure Enclave [S10].
- **FACT-R/INFERENCE:** `picasso` không có Apple-certified Secure Element trong Apple trust chain. Có hay không một secure element/NFC controller Qualcomm/Xiaomi trên bo máy không thay đổi kết luận server trust.

### 4.6 MLB/ROM/SystemUUID/SystemSerialNumber/SystemProductName — chủ yếu macOS/Hackintosh

- **FACT-C:** tài liệu OpenCore/Hackintosh coi MLB, ROM, SystemProductName, SystemSerialNumber, SystemUUID là các trường cần thiết cho iServices trên macOS; chính các maintainer thừa nhận cơ chế detection không tuyến tính, thay đổi theo thời gian/region/attempts và không thể biết chắc [S16H][S17].
- **FACT-A:** trên Mac Apple silicon, activation/Activation Lock có cơ chế riêng với LocalPolicy, UIK/OIK/ucrt/RemotePolicy và Secure Enclave/Secure Storage Component [S5][S6]. Đây không phải mô hình SMBIOS của Hackintosh Intel.
- **INFERENCE:** MLB/ROM không phải thành phần trung tâm của iOS ARM64 activation chain; không nên chiếu kinh nghiệm Hackintosh sang picasso/iOS.

### 4.6.1 macOS Apple silicon khác Hackintosh ở đâu

**FACT-A** [S24]: trên Mac Apple silicon, khi macOS được cài từ factory hoặc tethered erase-install, restore environment tạo Owner Identity Key (OIK) trong Secure Enclave và khởi tạo User Identity Key (UIK) cho Activation Lock. Khi xin UIK certification, device đưa các LocalPolicy constraints vào request; nếu server cấp `ucrt`, nó chứa cả server-imposed và user-requested constraints. Sau đó certification request cho public key của OIK được gửi tới BAA; BAA verify bằng public key từ `ucrt` trong database và cấp Owner Identity Certificate (OIC). Từ đó Secure Enclave attach OIC khi ký LocalPolicy, còn LLB tin chain BAA/OIC/LocalPolicy.

**INFERENCE:** đây là cơ chế boot-policy/Activation Lock rất khác iOS và càng khác Hackintosh Intel. Trên Hackintosh không có Secure Enclave/OIK/UIK/OIC chain; các SMBIOS identifiers chỉ là self-asserted compatibility identity. Ngược lại, kinh nghiệm Hackintosh về serial/MLB/ROM không chứng minh gì về việc iOS server enforce hay không enforce SEP attestation.

### 4.7 Activation record, DeviceCertificate, UCRT

**FACT-M:** activation record được `mobileactivationd` lưu tại `/private/var/mobile/Library/mad/activation_records/activation_record.plist`; bản ghi quan sát gồm [S13]:

- `DeviceCertificate`: issuer “Apple iPhone Device CA”, valid khoảng 3 năm; được dùng như `x-push-cert` trong iMessage/FaceTime registration; certificate không embed hardware identifier.
- `UniqueDeviceCertificate` (UCRT): issuer `FDRDC-UCRT-SUBCA`, valid khoảng 7 ngày; subject có chip ID/ECID; extension chứa board/chip identifiers, ECID, serial, UDID, IMEI/MEID, MACs, SEID; nó chứng nhận UIK trong Secure Enclave.
- `AccountToken` + signature/cert: chứa serial/UDID/IMEI/MEID/IMSI/ICCID/activation ticket; Leith không quan sát thấy nó được gửi trong traffic sau activation.
- `FairPlayKeyData` và regulatory/configuration fields.

**FACT-A:** Apple nói Setup Assistant trên iOS/iPadOS/visionOS không tiếp tục trừ khi lấy được valid activation certificate; Activation Lock được enforce trong activation process sau Wi-Fi selection [S5].

**UNKNOWN về terminology:** Apple không định nghĩa công khai “activation certificate” ở mức artifact là chính `DeviceCertificate`, `UniqueDeviceCertificate`/UCRT, hay toàn bộ activation record. Báo cáo này vì vậy dùng tên artifact quan sát được (`DeviceCertificate`, `UCRT`, `AccountToken`) thay vì đồng nhất chúng chỉ từ tên gọi.

### 4.8 Pairing/lockdown

- **FACT-A:** iOS/iPadOS dùng pairing model để kiểm soát host computer; user phải unlock/chấp nhận pairing, host/device trao đổi RSA public keys, host nhận key mở escrow keybag, rồi dùng encrypted SSL session cho sync/diagnostics/development. Pairing record hết hạn nếu không dùng quá 30 ngày trên iOS 11+ [S9].
- **FACT-C:** `lockdownd` là broker trung tâm; `com.apple.mobileactivationd` là service activation được start qua lockdownd. libimobiledevice expose API query activation state, create activation info/session info, activate/deactivate [S14].
- **FACT-R:** board hiện disable `com.apple.mobile.lockdown` và `com.apple.mobile.keybagd` trong offline launch policy [R6]. Do đó thiếu pairing/lockdownd trên picasso là **local blocker riêng**, độc lập với server trust.

### 4.9 TSS/signing khác activation

- **FACT-A:** personalized update/restore signature là signing server cấp signature có ECID để chống downgrade/transferable firmware; nó được kiểm tra trong boot/update chain [S15][S16].
- **INFERENCE:** TSS/personalization không phải activation và không phải iService runtime attestation. Một thiết bị đã boot được không có nghĩa nó activated hay được Apple services tin là genuine. Ngược lại activation thành công cũng không bypass secure boot/signing.

---

## 5. Secure Enclave/SEP: public biết gì

### 5.1 Kiến trúc và key generation

**FACT-A** [S1]:

- SEP là processor riêng chạy Apple-customized L4 microkernel (`sepOS`), isolated khỏi AP, có Boot ROM immutable root of trust. Nó không chỉ là một trusted application trong ARM TrustZone của AP.
- sepOS image do AP gửi tới SEP Boot ROM; Boot ROM verify hash/signature trước khi boot. A10+ lock hash sepOS vào register; A13+ Boot Monitor duy trì stronger integrity hash.
- UID là root cryptographic key unique per device, random/fused trong manufacturing; từ A9 nó được SEP TRNG tạo và ghi fuse trong SEP, không visible cho Apple/supplier. GID là group key chung theo SoC.
- UID/GID không qua JTAG/debug; hardware keys derived từ UID/GID ở AES Engine/PKA không visible ngay cả cho sepOS.
- Secure nonvolatile storage/Secure Storage Component cung cấp entropy, anti-replay và counter lockboxes; passcode-protected data gắn với passcode entropy + UID.
- PKA hỗ trợ RSA/ECC; OS-bound keys dùng UID + hash sepOS.

### 5.2 Passcode, Face ID/Touch ID, keychain, keybag

**FACT-A** [S11][S12]:

- Keychain metadata key được Secure Enclave bảo vệ; secret key luôn cần round-trip qua Secure Enclave. ACL cho keychain items được evaluate trong Secure Enclave và chỉ release cho kernel khi constraints đạt.
- User/device keybags chứa wrapped class keys. Trên A9+ keybag locker được bảo vệ bởi Secure Enclave-controlled anti-replay value. Secure Enclave quản lý user keybag và có thể báo lock state chỉ khi class keys accessible/unwrapped.
- Face ID/Touch ID/Optic ID không đơn giản “unlock file”; biometric subsystem trong SEP wrap/unwrap Data Protection keys. Sau reboot hoặc policy events, các key bị discard và cần passcode/password.

### 5.3 Apple Pay

**FACT-A** [S10]:

- Secure Element là chip Java Card chứng nhận cho payment credentials; NFC controller route communication giữa AP, Secure Element và POS terminal.
- Secure Enclave quản lý authentication/authorization; payment chỉ xảy ra sau khi Secure Element nhận authorization từ Secure Enclave. Intent được truyền trực tiếp tới Secure Element/Secure Enclave khi khả dụng, không qua AP.
- Apple Pay servers quản lý setup/provisioning và Device Account Numbers trong Secure Element.

**INFERENCE mạnh:** mất một trong ba trụ cột — Secure Element Apple-certified, Secure Enclave Apple, secure intent/NFC path — thì không thể có Apple Pay đầy đủ. `picasso` thiếu cả ba theo Apple trust model.

### 5.4 Attestation: server có thể kiểm tra gì, cái gì chỉ local

**Server có thể kiểm tra / quyết định cấp chứng nhận** — **FACT-A** [S2]:

1. SEP tạo hardware attestation chứa identifiers của main logic board, public key của attested key, hashes sepOS/LLB/OS Image4 manifests, ECID/ChipID và freshness code.
2. Structure này được ký bởi UIK, liên kết attestation với một identity mà Apple có thể truy về activation record và manufacturing record.
3. Apple attestation server validate UIK signature, lookup `ucrt`, lookup `scrt`/SIK manufacturing record, verify hardware component identifiers, rồi mới cấp attestation certificate. Nếu không nhận ra genuine Apple hardware thì không cấp.
4. Nếu hashes software không match build records, Apple nói OID tương ứng bị omit/blank; không phải tự động fail chỉ vì build không nhận ra. Tuy nhiên hardware identity mismatch thì fail.

**Chỉ local / không thể server-check trực tiếp:**

- UID/GID raw keys: không Apple/supplier nào đọc được; server chỉ kiểm tra hiệu ứng mật mã qua cert chain/attestation.
- Passcode verification, biometric matching, key unwrap, ACL evaluation, passcode attempt counters, Apple Pay user authorization: xảy ra trong SEP/Secure Element/local hardware boundary. Server có thể thấy kết quả gián tiếp nhưng không “kiểm tra” passcode/biometric.
- Keychain/item protection semantics: chủ yếu local Data Protection; server không thể biết một keychain item có thật sự được UID-backed trừ khi một attestation riêng chứng minh key/state.

**UNKNOWN:** chính xác opaque format và toàn bộ fields trong Secure Enclave attestation blob runtime của consumer services; Leith ghi blob 668-byte không decode được [S13].

---

## 6. Activation flow trên iOS

### 6.1 Tên thành phần đúng theo bằng chứng public

- **`mobileactivationd` / `com.apple.mobileactivationd`**: daemon/service xử lý activation state, activation info/session info và cài activation record. **FACT-C/FACT-M** [S13][S14].
- **MobileActivation.framework**: client/framework phía userland xuất hiện trong endpoint/user-agent và binary analysis. **FACT-M** [S13].
- **`lockdownd` / `com.apple.mobile.lockdown`**: broker/pairing/trust relationship cho host services; không phải activation server và không thay thế mobileactivationd. **FACT-A/FACT-C** [S9][S14].
- **`activationd`**: có bằng chứng cộng đồng về `com.apple.activationd` trong ngữ cảnh macOS/MDM enrollment, nhưng không có bằng chứng public mạnh rằng đây là daemon activation chính trên iOS. Trong phạm vi iOS, dùng `mobileactivationd` là tên có bằng chứng tốt nhất. **UNKNOWN/LOW CONFIDENCE cho activationd trên iOS.**
- **CommCenter/baseband**: cung cấp SIM/carrier/baseband identity và sau activation có thể report activity/phone-number notification tới activation server. Không phải factory activation daemon chính. Các endpoint `certifySB`/`baseband` xuất hiện trong binary nhưng public evidence chưa đủ để gán semantics chính xác; không được suy diễn chúng thành carrier activation hay SEP attestation. **FACT-M + UNKNOWN** [S13].
- **Albert / activation server**: endpoint server-side cho activation. Apple không publish protocol chi tiết; public evidence là community/reverse engineering/đo traffic. **FACT-M/FACT-C**.
- **TSS/signing server**: personalization/anti-downgrade cho install/update; khác activation. **FACT-A** [S15][S16].

### 6.2 Factory activation

**FACT-M** từ Leith và libimobiledevice/macdocs [S13][S14][S18]:

1. Device tạo activation/session info qua `mobileactivationd`.
2. Có handshake tới `albert.apple.com/deviceservices/drmHandshake`, sau đó activation request tới `.../deviceActivation` (host Mac/Finder/libimobiledevice chỉ forward; handset tạo message). Binary analysis còn thấy các endpoint `deviceservices/session`, `ucertVend`, `certifySB`, `baseband`, `humb.apple.com/humbug/baa` và `tbsc.apple.com/ingest/register`; việc binary chứa tên endpoint không chứng minh endpoint đó được dùng trong capture cụ thể.
3. ActivationInfoXML là plist FairPlay-signed chứa hardware/device fields: serial, UDID, ECID, IMEI/MEID nếu có, MAC addresses, ProductType/Model/BoardId/ChipID/BuildVersion/RegionInfo/SigningFuse/FMiPAccountExists.
4. Request còn chứa proof: `FairPlayCertChain`, `FairPlaySignature`, `DeviceCertRequest`, `RKCertification`, `RKSignature`, `UIKCertification`, baseband master key hash. Report nhấn mạnh `mobileactivationd` import `SecKeyCreateAttestation`.
5. Server trả activation record như mục 4.7.

**FACT-A bổ sung:** Apple nói SIK được dùng trong activation để verify rằng Secure Enclave của thiết bị đang activate nắm private key tương ứng; `ucrt` trong activation record được liên kết ngược với `scrt`/manufacturing record khi attestation server cần xác minh device [S2]. Đây là lý do factory activation không thể được xem chỉ là server tin self-reported serial/UDID.

**FACT-A:** activation certificate là điều kiện để Setup Assistant tiếp tục; tethered activation qua Apple Configurator/host Mac không bypass Activation Lock [S5][S6].

### 6.3 Activation Lock

**FACT-A** [S5]:

- Activation Lock bật khi user sign in Apple Account và bật Find My; nó vẫn còn sau erase.
- Nó được enforce trong activation process sau Wi-Fi selection. Device gửi request tới activation server để lấy activation certificate.
- Nếu bị lock, chỉ mở bằng credential Apple Account đã bật, passcode trước đó, hoặc bypass code/MDM server-side trong supervised deployment.

**INFERENCE:** Activation Lock không phải một file local có thể “sửa” hợp lệ; nó là server-side account-device linkage được kiểm tra khi activation. Báo cáo này không trình bày bất kỳ bypass nào.

### 6.4 Carrier activation/registration

- **FACT-A:** Apple support tách activation server unavailable khỏi SIM/eSIM invalid/unsupported; một số activation ở Mỹ có xác nhận phone number/billing zip/last-four SSN. Đây là carrier/account activation hoặc anti-fraud flow, không đồng nhất với factory activation [S7][S8].
- **FACT-M:** sau activation, CommCenter có thể gửi `deviceservices/activity/activation` và `phoneNumberSimNotification` tới Albert với hardware/SIM identifiers [S13].

**UNKNOWN:** tương tác chính xác giữa activation server và carrier server/eSIM provisioning trên từng model/region/iOS version.

### 6.5 Service registration

- iMessage/FaceTime dùng Apple Identity Service (IDS) và APNs; devices registered với identity certificates/keys. **FACT-A** [S19][S20].
- Leith quan sát activation-issued `DeviceCertificate` được gửi như `x-push-cert` trong iMessage/FaceTime registration; các trường `validation-data`/`absinthe-*` vẫn opaque. **FACT-M + UNKNOWN** [S13].
- Apple Account/GrandSlam và AppleMediaServices có anisette machine IDs/OTP sau provisioning; provisioning GrandSlam quan sát được có BAA certificate và signatures. **FACT-M** [S13].

---

## 7. Valid activated device versus cryptographic attestation

### 7.1 Ba lớp kiểm tra cần tách bạch

1. **Self-reported device identity:** serial/UDID/model/MAC do client gửi. Server có thể log/correlate/reject nếu format hay consistency sai, nhưng client không được tin chỉ vì gửi đúng format.
2. **Possession of activation-issued material:** ví dụ `DeviceCertificate`/push cert, activation record, push token. Mạnh hơn self-report vì server chỉ cấp sau activation, nhưng vẫn cần biết key/cert này có hardware-bound không và server có enforce không.
3. **Cryptographic hardware attestation:** proof từ SEP keys chain tới SIK/UCRT/manufacturing record. Đây là mức mạnh nhất và là thứ picasso không thể tái tạo hợp lệ.

### 7.2 Những gì public biết chắc

- **Managed Device Attestation:** server-enforced hardware attestation rõ ràng, dùng Secure Enclave và Apple attestation servers; iOS 16+, A11+. **FACT-A** [S2][S3][S4]. `iPhone10,3` là A11 nên model mục tiêu *trên phần cứng thật* có khả năng này; `picasso` thì không.
- **App Attest/DeviceCheck API:** app tạo hardware-based key trong Secure Enclave, Apple certify key, server của app verify attestation/assertions. Đây là cơ chế cho third-party apps, không chứng minh consumer iServices dùng cùng exact API. **FACT-A** [S21].
- **Private Relay token activation:** trong 31/31 request quan sát được, Leith decode `fetchAuthTokens` có `authType=BAA`, BAA cert chain và ECDSA signature; server cấp tokens theo device authentication. **FACT-M** [S13]. Đây là hard evidence cho BAA mode của một service cụ thể; schema có alternative `ANISETTE`, nên không được suy ra mọi token activation luôn bắt buộc BAA.
- **GrandSlam machine provisioning:** start/finish provisioning mang serial/UDID, `X-Apple-Baa`, và signatures bằng BAA key. **FACT-M** [S13]. Điều này chứng minh provisioning Apple Account device authentication có attestation trong capture.
- **BAA keys:** các key visible trong keychain dưới token ID `com.apple.setoken:aks` (AppleKeyStore instance của Secure Enclave token). Paper nói điều này chứng tỏ OS records chúng là Secure Enclave keys, nhưng không chứng minh trực tiếp vị trí vật lý của private key; vì vậy không nên diễn giải xa hơn. **FACT-M + limitation** [S13].

### 7.3 Những gì chưa biết

**UNKNOWN lớn nhất:** server-side enforcement matrix của consumer iServices. Cụ thể chưa có bằng chứng public đủ mạnh để trả lời dạng:

- Endpoint Apple ID/iCloud nào chấp nhận chỉ password/2FA + self-reported anisette cũ?
- Endpoint nào bắt buộc BAA fresh/valid trên mọi request?
- Khi nào server risk-engine quyết định hard fail, soft fail, hoặc challenge thêm?
- DeviceCertificate activation-issued có đủ cho iMessage/FaceTime registration trong mọi điều kiện không, hay còn cần attestation khác?

Một bằng chứng ngược chiều cần ghi nhận: kinh nghiệm Hackintosh cho thấy một số consumer iServices trên macOS từng có thể hoạt động trên x86 non-Apple không có Secure Enclave chain, với policy phụ thuộc nhiều yếu tố và thay đổi theo thời gian [S16H][S17]. Điều này **không** chứng minh iOS chấp nhận non-Apple hardware — client macOS Intel khác iOS và chính sách server có thể khác theo platform — nhưng nó là lý do không được khẳng định mọi consumer service đều universally hard-enforce cryptographic attestation.

Vì server policy không public và có thể thay đổi, một negative/positive test đơn lẻ trên picasso vẫn không chứng minh rule tổng quát; nó chỉ là observation có kiểm soát.

---

## 8. Ma trận identity/trust element

**Cách đọc:** các cột “nơi tạo/lưu” và “ai verify” tóm tắt FACT đã được phân tích/cite trong sections 4-7; “picasso implication” là INFERENCE trừ khi ghi UNKNOWN. “Hard” ở đây nghĩa là không thể đạt cùng trust semantics trên picasso bằng software compatibility hiện tại, không phải khẳng định rằng mọi endpoint server đều kiểm tra yếu tố đó.

| Identity/trust element | Nơi tạo / lưu | Ai verify | iServices impact | Picasso implication |
|---|---|---|---|---|
| UDID | AP/device identity; older generation SHA-1(serial+ECID+MACs), newer chipID-ECID form [S13] | Activation server, Apple ID/App Store/iCloud/IDS, attestation infrastructure | Correlation/provisioning; UDID-bound anisette | ADT seed không phải Apple silicon ID; không manufacturing-backed UDID. **Hard nếu server validate/attest; UNKNOWN nếu chỉ consistency check.** |
| ECID | Apple CPU manufacturing/fuses, 64-bit nonsecret [S15] | Signing server, activation/attestation servers, boot chain | Firmware personalization + identity | SM7250 không có Apple ECID trong Apple manufacturing DB. `unique-chip-id` ADT chỉ seed IOPlatformUUID [R5]. **Hard cho genuine attestation.** |
| ChipID/BoardID/ProductType | Apple SoC/board/device tree | Server compare với manufacturing/build records | Model compatibility + attestation | Userland giả lập iPhone10,3 nhưng physical measurements không phải D22/A11. **Hard cho attestation.** |
| Serial number | Factory manufacturing record | Activation/attestation servers; protected MobileGestalt local | Correlation, activation record, risk checks | Không có serial Apple hợp lệ thuộc phần cứng này; không được giả mạo. **UNKNOWN nếu chỉ self-report, hard trong attestation.** |
| Wi‑Fi/BT MAC | Network hardware/factory calibration | Activation/BAA/manufacturing consistency | Identity extension trong UCRT/BAA | MAC Xiaomi không khớp Apple manufacturing record; nếu được attest thì fail. **Hard trong attestation.** |
| IMEI/MEID/ICCID/IMSI | Baseband/SIM/carrier | Activation/carrier/Apple servers | Cellular identity, carrier activation, activation reports | CommCenter disabled và baseband Apple stack absent; no-SIM activation có thể tồn tại nhưng model/region dependent. **UNKNOWN cho activation, local hard cho carrier features.** |
| SEID | NFC Secure Element | Apple Pay/attestation/Private Relay cert extensions | Payment + một số device certs | Không Apple-certified Secure Element. **Hard cho Apple Pay và SEID-dependent attestation.** |
| SIK/SCRT | SIK generated inside SEP during manufacturing; SCRT issued by Apple from collected public key | Apple activation/attestation servers lookup manufacturing record | Root of hardware identity | Không tồn tại trên picasso. **Hard blocker tuyệt đối.** |
| UIK/UCRT | UIK generated/held in SEP at activation; UCRT issued by activation server | Apple activation/attestation servers; UIK signs hardware attestation | Activation identity + attestation signing | Không SEP/UIK; không UCRT hợp lệ. **Hard blocker.** |
| DeviceCertificate | Apple activation server, valid multi-year; stored in activation record | IDS/APNs/service registration; server issuer | Push identity for iMessage/FaceTime registration | Picasso không thể freshly obtain cert hợp lệ cho chính nó; repo chưa có evidence về một cert hợp lệ hiện hữu. **Hard in practice cho service registration nếu cert này required.** |
| BAA/RK/reference key + cert | New service key recorded under Secure Enclave token ID; exact physical private-key location not proven by capture; BAA issues cert after validating UIK/SIK chain | Apple service receiving cert+signature; Apple attestation server | Strong device authentication for services | Không SEP token/reference-key contract, không BAA chain hợp lệ. **Hard wherever required; UNKNOWN exact endpoint enforcement.** |
| Activation record | Apple server response, stored by mobileactivationd | mobileactivationd/Setup/local services; server-issued artifacts used later | Gate setup + supplies push/UCRT credentials | Không thể tạo hợp lệ locally; không được copy/inject. **Hard cho legitimate activated state.** |
| AccountToken/ticket | Apple activation server inside activation record | mobileactivationd/local activation checks | Activated state metadata | Như activation record. **Hard.** |
| Anisette AuthKit X-Apple-I-MD-M | `adid` derives from provisioning state bound to UDID; GrandSlam provisioning observed with BAA certs/signatures | GrandSlam/Apple ID services | Apple ID device authentication and anti-fraud | Không provisioning state hợp lệ từ UDID thật; không BAA-backed provisioning như capture. **Hard nếu required; UNKNOWN mức enforce per request.** |
| Anisette App Store X-Apple-AMD-M | `adid` derives from separate provisioning state bound to UDID; capture sends `guid`=UDID and does not show the GrandSlam-style BAA exchange | AppleMediaServices/App Store auth/purchase servers | App Store/AppleMediaServices device authentication and anti-fraud | Không UDID manufacturing-backed/provisioning state hợp lệ; public evidence does not prove SEP attestation is mandatory here. **UNKNOWN.** |
| APNs push token | APNs/server-client registration | APNs/services routing | Notification delivery | Có thể là service registration không trực tiếp attestation; picasso còn daemon/network/activation dependencies. **UNKNOWN.** |
| iMessage keys | Generated on device, stored keychain; IDS publishes public keys | IDS/peers verify keys/signatures; keychain local protection | E2E encryption identity | Crypto math có thể chạy, nhưng key protection không hardware-equivalent; registration còn activation/server gate. **Soft local, UNKNOWN/hard server.** |
| Keychain/Data Protection keys | SEP UID/passcode/anti-replay/keybags | Mostly local SEP, not server | Tokens/certs for iCloud/iMessage/APNs | Repo chỉ software wrap/compat stub; no keybag/passcode protection. **Soft functional maybe, hard security-equivalence failure.** |
| Pairing record/escrow keybag | Created locally after user unlock/passcode + host public key exchange | Device verifies host; not Apple server | Sync/diagnostics/backup, not iService identity | `lockdownd` disabled in board; host pairing unavailable/misleading. **Local hard until daemon enabled, but not server blocker.** |
| sepOS/LLB/OS measurements | Measured into hardware registers during boot | SEP includes in hardware attestation; Apple server compares known builds | Security posture attestation | Custom UniXNU/UEFI không match official build records; theo Apple, unknown hash có thể làm OID blank/omitted rather than automatic fail, nhưng genuine hardware chain vẫn absent. **Hard in practice.** |
| TSS/personalized Image4 signature | Apple signing server, ECID-bound | Device boot chain locally | Install/update/anti-rollback, not activation | Custom boot không đi path này; không nói gì về iServices. **Not applicable/hard for stock restore model.** |
| MLB/ROM/SystemUUID/SystemSerialNumber/SystemProductName | Mac SMBIOS/NVRAM identity; Apple manufacturing on real Macs | macOS iServices/server risk/consistency; exact rules unknown | macOS iCloud/iMessage/FaceTime sign-in | Không áp dụng trực tiếp cho iOS picasso; chỉ quan trọng nếu nghiên cứu macOS/Hackintosh. **Mostly not applicable.** |
| FMiPAccountExists field | Client-reported boolean trong ActivationInfoXML | Activation server may consume/correlate it | Input to activation policy/risk flow; không phải proof của lock state | Không nên diễn giải như Activation Lock state; picasso self-report không có trust value. **UNKNOWN semantics beyond field presence.** |
| Activation Lock state | Server-side Apple Account/Find My linkage | Activation server | Blocks activation of locked device | Không được thao tác/bypass; picasso không thể tạo legitimate activation/Find My state cho chính nó. **Hard and out of scope.** |

---

## 9. Tác động lên picasso theo từng iService

### Bảng tóm tắt hard/soft/unknown

| Service / khả năng | Kết luận picasso | Lý do chính |
|---|---|---|
| Factory activation hợp lệ như iPhone thật | **HARD** | Cần genuine hardware/SEP/SIK/UIK/FairPlay/activation server manufacturing chain; picasso không có. |
| Activation Lock compatibility | **HARD / out of scope** | Server-side enforcement; không thể và không được bypass/emulate. |
| iCloud sign-in/basic sync | **UNKNOWN, nhưng rủi ro hard cao** | GrandSlam provisioning quan sát có BAA/serial/UDID; exact enforcement per endpoint unknown. Local keychain/anisette/activation dependencies cũng thiếu. |
| iCloud Keychain | **UNKNOWN server; security semantics hard-not-equivalent local** | Syncing keys có thể là keychain keys local, nhưng trust circle/approval/account flows có thể cần Apple ID device authentication. Trên picasso key protection không UID/SEP-backed. |
| iMessage | **HARD in practice; exact post-registration server enforcement UNKNOWN** | Registration dùng activation-issued `x-push-cert`/DeviceCertificate; no valid activation → no legitimate registration. Chưa chứng minh mọi request đều cần fresh attestation. |
| FaceTime | **HARD in practice; exact post-registration server enforcement UNKNOWN** | Cùng IDS/APNs/push-cert model với iMessage; no valid activation thì registration không hợp lệ. |
| App Store sign-in/purchase/download | **UNKNOWN, với hard dependencies nếu anisette/FairPlay/attestation enforced** | App Store anisette provisioning bound to UDID; FairPlay signing tied to UDID trong capture. Chưa có proof public về server hard-fail matrix. |
| Find My online/basic | **UNKNOWN** | Có thể phụ thuộc iCloud account/device registration; exact server checks unknown. |
| Find My offline finding | **HARD in practice on current picasso; exact server attestation requirement UNKNOWN** | Offline finding cần keychain/E2E keys/Bluetooth/radio stack và iCloud/Find My registration; picasso hiện thiếu nhiều mảnh local và activation hợp lệ, nhưng public docs không nói offline-finding crypto tự nó bắt buộc SEP attestation. |
| Activation Lock | **HARD / out of scope** | Server-side enforcement tied to legitimate activation/Apple Account; không thể và không được bypass/emulate. |
| Apple Pay | **HARD** | Cần Apple-certified Secure Element, Secure Enclave authorization, secure intent/NFC path, provisioning server. |
| Private Relay token activation, BAA mode | **HARD cho BAA mode; UNKNOWN cho generic service** | Trong capture `authType=BAA` có cert+signature; picasso không thể có BAA cert hợp lệ. Schema có alternative `ANISETTE`, nên chưa chứng minh generic token activation luôn bắt buộc BAA. |
| Managed Device Attestation / ACME hardware-bound keys | **HARD** | Apple explicitly requires Secure Enclave, A11+ genuine device and manufacturing chain. |
| App Attest/DeviceCheck as API | **HARD** | App Attest generates keys in Secure Enclave; no Apple SEP → unsupported hoặc không thể attest. |
| Local keychain/Data Protection equivalence | **HARD not-equivalent** | Repo hiện dùng software compatibility stubs; không hardware keybag/passcode/UID protection. Một số chức năng có thể “chạy” nhưng không cùng security model. |

### 9.1 iCloud

**FACT-M:** trong capture, GrandSlam machine provisioning cho Apple ID authentication xảy ra 31 phút sau activation và được trigger bởi `searchpartyd` (Find My); request mang serial, UDID, BAA certificate chain compressed trong `X-Apple-Baa`, và signatures bằng BAA key. Provisioning tạo persistent UDID-bound state trong `adi.pb`; machine ID/OTP sau đó xuất hiện trong hàng nghìn request [S13].

**INFERENCE mạnh:** nếu server yêu cầu anisette hợp lệ được provision từ device thật, picasso fail. Nếu endpoint nào đó chỉ cần Apple Account credential/2FA và chấp nhận thiết bị không attested, picasso có thể đi xa hơn, nhưng đó là **UNKNOWN** và không nên kỳ vọng ổn định.

**FACT-R:** các daemons như `bird` (iCloud Drive), `syncdefaultsd`, keybagd, lockdown đang bị disable hoặc local dependencies chưa đầy đủ [R6]. Vì vậy fail đầu tiên có thể là local service/daemon chứ không phải server.

### 9.2 iMessage và FaceTime

**FACT-A:** iMessage uses IDS to retrieve public keys/APNs addresses for devices; messages are individually encrypted and signed per device. FaceTime uses APNs/registered devices, identity certificates, shared secrets và SRTP/E2E encryption [S19][S20].

**FACT-M:** DeviceCertificate từ activation được observe như `x-push-cert` trong registration iMessage/FaceTime [S13].

**INFERENCE:** nếu registration thật sự yêu cầu `x-push-cert` activation-issued, picasso không thể freshly obtain credential đó một cách hợp lệ và rất có khả năng fail sớm. Tuy nhiên chưa đủ bằng chứng để nói credential này bắt buộc trong mọi điều kiện hay mọi message request đều cần SEP attestation fresh; server có thể rely on registration + risk checks.

### 9.3 App Store

**FACT-M:** App Store/AppleMediaServices có anisette riêng `X-Apple-AMD-M`; provisioning trao đổi với server và state stored trong `adi.pb`, bound to UDID. FairPlay signing session lấy 20-byte identifier đúng bằng UDID binary trong capture [S13].

**UNKNOWN:** đây là evidence of device identity use, không phải proof rằng SEP attestation bắt buộc trong từng purchase/download. Có thể có risk-based enforcement hoặc chỉ consistency/anti-fraud.

### 9.4 Find My

**FACT-A:** offline finding dùng EC P-224 key pair và secret SK0 generated on device, sync qua iCloud Keychain end-to-end; finder network dùng Bluetooth. Find My token là keychain item class “Always” [S22][S11].

**FACT-M:** trong capture, GrandSlam provisioning được trigger bởi `searchpartyd` (Find My) và có BAA-backed headers [S13].

**INFERENCE:** basic online Find My phụ thuộc đăng nhập/registration server — exact enforcement unknown. Offline finding/Activation Lock phụ thuộc nhiều local hardware/service pieces; trên picasso bluetooth/radio stack chưa hoàn chỉnh, genuine activation/identity chưa được chứng minh và không thể freshly establish hợp lệ, keychain không tương đương → hard in practice.

### 9.5 Apple Pay

**HARD.** Đây là kết luận chắc nhất vì official Apple architecture yêu cầu cả Secure Element và Secure Enclave. Không có cách nào một software keychain trên AP thay thế payment credential trong Secure Element chứng nhận EMV hoặc secure authorization path.

### 9.6 App Attest / Managed Device Attestation

Mặc dù không phải “consumer iService” trực tiếp, hai feature này là nhóm chắc chắn impossible:

- App Attest: key private stored trong Secure Enclave; Apple servers certify key; `isSupported` có thể false trên thiết bị không hỗ trợ [S21].
- Managed Device Attestation: Apple nói rõ chỉ iPhone/iPad/Apple TV A11+ và Mac Apple silicon; dùng Secure Enclave + Apple attestation servers [S2][S3].

`picasso` là Qualcomm SM7250 chạy kernel/userland lai; nó không phải A11 Apple silicon dù userland giả lập model iPhone10,3.

---

## 10. Cách quan sát hợp pháp và phân biệt lỗi

Mục tiêu là phân biệt **local missing daemon** / **service rejection** / **attestation failure** mà không vượt hay giả mạo. Chỉ dùng thiết bị và Apple Account thuộc sở hữu người thí nghiệm, tốt nhất là test account không chứa dữ liệu nhạy cảm.

### 10.1 Nguyên tắc

1. **Không thay đổi identity.** Không nhập serial/UDID/ECID của thiết bị khác; không copy activation record, certificates, keychain items, FairPlay data hay push certs giữa các máy.
2. **Không bypass.** Không patch mobileactivationd/lockdownd/server responses; không chặn/xoá Activation Lock; không can thiệp thiết bị không sở hữu.
3. **Chụp evidence tối thiểu.** Không publish serial/UDID/ECID/IMEI/MAC/cert/keys/token; redact hoặc hash có salt khi lưu trữ.
4. **Dùng control.** So sánh cùng account/network/time giữa picasso và một Apple device thật thuộc sở hữu; nếu khác nhau, mới có cơ sở tách server-side rejection khỏi local misconfiguration.
5. **Không suy rộng từ một lần fail.** Server policy có thể risk-based; một lần fail/pass chỉ là observation tại thời điểm đó.

### 10.2 Dấu hiệu local missing daemon/service

Các dấu hiệu nghiêng về local blocker:

- Process/daemon không chạy, bị disable trong launchd policy, crash trước khi tạo outbound connection.
- Không có DNS/TCP/TLS connection tới endpoint tương ứng khi user thực hiện action.
- Log XPC/IOKit cho thấy service không tìm thấy (`service not found`, connection refused, `NotOpen`, unsupported selector), hoặc AppleKeyStore/lockdownd/keybagd không sẵn sàng.
- Trên picasso, biết trước các local facts: `lockdownd` và `mobile.keybagd` đang disabled [R6]; AppleKeyStore chỉ compatibility stub [R1][R2]; CommCenter disabled [R6].

### 10.3 Dấu hiệu server rejection

Nghiêng về server rejection khi:

- Daemon đúng đã chạy và tạo TLS session tới Apple endpoint.
- Lỗi xuất hiện sau response, không phải trước khi kết nối.
- Log daemon có error code sau khi nhận response; nếu capture chỉ ở mức TCP/TLS metadata thì không kết luận semantic lỗi, chỉ nói “failure after server round-trip”.
- Control device thật cùng account/network thành công còn picasso fail ở cùng bước.

Không được suy ra “attestation failure” chỉ từ HTTP 401/403/500 hoặc generic sign-in error.

### 10.4 Dấu hiệu attestation failure

Chỉ nên gọi là attestation failure khi có một trong các bằng chứng sau:

- Local API/log chỉ rõ key attestation/certification không tạo được: ví dụ failure trong `SecKeyCreateAttestation`, App Attest/DCError, DeviceIdentity/BAA request failure trước khi có cert.
- Không thể tạo Secure Enclave-backed key/reference key, hoặc token `com.apple.setoken:aks` absent trong control flow mà trên thiết bị thật tồn tại.
- Server trả refusal trong BAA/attestation issuance sau khi nhận hardware attestation; cần log/error rõ, không chỉ timeout.
- Certificate chain không được issue trong khi control device cùng điều kiện được issue.

### 10.5 Quan sát network hợp pháp

- DNS/TCP/TLS metadata, packet timing và endpoint names có thể thu thập trên mạng/thiết bị của mình mà không cần giải mã nội dung.
- Nếu cần plaintext research như Leith, chỉ thực hiện trên thiết bị/test account của chính mình, tuân thủ luật và terms áp dụng; tài liệu này không cung cấp hướng dẫn bypass certificate pinning hay giả mạo client.
- Ưu tiên logging do chính hệ thống cung cấp: console/sysdiagnose/idevice syslog/Apple Configurator trên thiết bị thật; trên picasso dùng CDC/SSH/log hiện có, không patch thêm binary để né validation.

---

## 11. Checklist thí nghiệm an toàn

### Phase A — baseline local, không cần Apple Account

- [ ] Ghi lại exact boot image/hash, board.toml/offline disabled jobs, kernel args, và trạng thái `mobileactivationd`, `lockdownd`, `keybagd`, `apsd`, `akd`, `itunesstored`, `CommCenter`.
- [ ] Xác nhận service AppleKeyStore publish properties `HardwareKeyProtection=false`, `CompatibilityStubs=true`, `UnprotectedStorageOnly=true`; không log key material.
- [ ] Kiểm tra có activation record hay không. Nếu có, chỉ ghi metadata/issuer/expiry; không copy hoặc publish.
- [ ] Kiểm tra DNS/TCP reachability tới `albert.apple.com`, `gsa.apple.com`, `humb.apple.com`, `*.ess.apple.com`, `auth.itunes.apple.com` mà không đăng nhập.

### Phase B — activation state read-only trên thiết bị của mình

- [ ] Dùng tooling interoperability hợp pháp như libimobiledevice/Apple Configurator/Finder để đọc activation state trên control device và, nếu lockdownd hoạt động, trên picasso.
- [ ] Không gọi deactivate trên thiết bị chính; nếu cần activation test, chỉ dùng spare/test device đã backup và thuộc sở hữu.
- [ ] Ghi nhận khác biệt: `Unactivated`/`Activated` local, daemon response, hay service unavailable.

### Phase C — service sign-in trên test Apple Account

- [ ] Tạo/ dùng Apple Account test thuộc sở hữu; bật 2FA hợp lệ; không dùng account có dữ liệu quan trọng.
- [ ] Control: đăng nhập trên Apple device thật cùng network/time; lưu high-level success path.
- [ ] Picasso: thử sign-in UI bình thường, không patch hay spoof; ghi exact UI error, daemon logs, network endpoint sequence.
- [ ] Phân loại lỗi bằng decision rules ở mục 10; nếu không đủ bằng chứng, ghi UNKNOWN.
- [ ] Không cố lặp brute-force/risk-trigger nhiều lần; server có thể throttle/lock account.

### Phase D — phân tích certificate/attestation ở mức metadata

- [ ] Trên control device, nếu đã có instrumentation hợp pháp, chỉ xác nhận presence/absence của BAA cert/key references và token ID; không exfiltrate private keys hay credentials.
- [ ] Trên picasso, xác nhận không có `com.apple.setoken:aks`/Secure Enclave token; đây là local architectural fact, không phải server bypass.
- [ ] Nếu BAA request không bao giờ được tạo, phân loại là local missing capability/daemon trước, không phải server rejection.

### Phase E — reporting

- [ ] Redact serial/UDID/ECID/IMEI/MEID/ICCID/MAC/SEID/token/certs.
- [ ] Luôn ghi model, iOS build, kernel/boot image hash, network, time, Apple Account type (test/primary), và control result.
- [ ] Ghi rõ evidence label cho mỗi conclusion; không dùng “server requires attestation” nếu chỉ thấy generic sign-in failure.

---

## 12. Câu hỏi còn mở

1. **Exact enforcement matrix** của iCloud/App Store/iMessage/FaceTime/Find My trên iOS 16.7.16: endpoint nào bắt buộc BAA/attestation, endpoint nào chỉ cần activation-issued cert/anisette/account credential? **UNKNOWN.**
2. DeviceCertificate hết hạn 3 năm thì renewal flow chính xác thế nào, và renewal có yêu cầu reactivation/attestation như factory activation không? **UNKNOWN.**
3. Vai trò đầy đủ của `validation-data`, `absinthe-*`, `kbsync`, FairPlayKeyData và blob Secure Enclave attestation trong IDS/App Store/FairPlay flows. **UNKNOWN vì opaque/public chưa decode.**
4. Mức khác biệt giữa iPhone10,3/iOS 16.7.16 target và iPhone 8/iOS 16.7.11 hay iPhone SE 2/iOS 18.5 trong các capture public. **UNKNOWN; cần control measurement hợp pháp.**
5. Trên picasso, thứ tự blocker thực tế đầu tiên là gì sau khi network ổn: lockdownd/keybagd disabled, AppleKeyStore unsupported selectors, mobileactivationd local failure, thiếu activation record, hay server rejection? **UNKNOWN cho tới khi chạy checklist read-only.**
6. Nếu một custom kernel boot trên Apple silicon thật (không phải picasso) có làm attestation omit OS-version OIDs hay fail toàn bộ attestation? Apple chỉ nói unknown build hashes bị omit/blank; policy cụ thể theo service là **UNKNOWN**. Câu hỏi này chỉ mang tính kiến trúc, không phải mục tiêu thực nghiệm hiện tại.
7. Liệu no-SIM/Wi‑Fi-only activation của model iPhone10,3 trên iOS 16.7.16 vào 2026 có còn được server chấp nhận không? Capture no-SIM public là iPhone SE 2/iOS 18.5; không suy rộng. **UNKNOWN.**

---

## 13. Nguồn và điều nguồn chứng minh

### 13.1 Nguồn Apple chính thức

- **[S1] Apple Platform Security — The Secure Enclave**  
  https://support.apple.com/guide/security/the-secure-enclave-sec59b0b31ff/web  
  Chứng minh: kiến trúc SEP/sepOS, UID/GID, AES Engine, PKA, secure storage, OS-bound keys, passcode/biometric trust boundary.

- **[S2] Apple Platform Security — Attestation process security**  
  https://support.apple.com/guide/security/attestation-process-security-sec97eb9e2f2/web  
  Chứng minh: quy trình hardware attestation; UIK-signed attestation; lookup `ucrt`/`scrt`; manufacturing record; hardware identifiers; behavior khi hashes không match build records.

- **[S3] Apple Platform Security — Managed Device Attestation**  
  https://support.apple.com/guide/security/managed-device-attestation-sec8a37b4cb2/web  
  Chứng minh: iOS 16/A11+ requirement; Secure Enclave-backed attestation; serial/UDID/sepOS/LLB/OS/freshness OIDs; hardware-bound key generation.

- **[S4] Apple Platform Deployment — Managed Device Attestation**  
  https://support.apple.com/guide/deployment/managed-device-attestation-dep28afbde6a/web  
  Chứng minh: enterprise deployment use case, ACME/DeviceInformation attestation và mục tiêu chống spoofed device properties.

- **[S5] Apple Platform Security — Activation Lock security**  
  https://support.apple.com/guide/security/activation-lock-security-sec0f8dfd030/web  
  Chứng minh: Activation Lock enforced in activation process; valid activation certificate required for Setup Assistant; Mac-specific LocalPolicy/T2 differences.

- **[S24] Apple Platform Security — LocalPolicy signing-key creation and management**  
  https://support.apple.com/guide/security/localpolicy-signing-key-creation-management-sec1f90fbad1/web  
  Chứng minh: macOS Apple silicon OIK/UIK/`ucrt`/OIC/LocalPolicy chain, BAA verification và khác biệt với mô hình Hackintosh SMBIOS.

- **[S6] Apple Platform Security — Apple Configurator security**  
  https://support.apple.com/guide/security/apple-configurator-security-sece6ced019e/web  
  Chứng minh: host Mac can restore/activate/prepare devices without device internet, but this does not bypass Activation Lock.

- **[S7] Apple Support — If you can't activate your iPhone or iPad**  
  https://support.apple.com/en-us/109326  
  Chứng minh: activation server, Wi‑Fi/cellular and SIM/eSIM errors are distinct operational causes; computer-assisted activation is legitimate.

- **[S8] Apple Support — phone-number confirmation during activation in the U.S.**  
  https://support.apple.com/en-us/109320  
  Chứng minh: một số activation có carrier/account confirmation flow riêng.

- **[S9] Apple Platform Security — Physical pairing model security**  
  https://support.apple.com/guide/security/physical-pairing-model-security-secadb5b6434/web  
  Chứng minh: lockdown/pairing trust model, RSA key exchange, escrow keybag, encrypted SSL session, 30-day expiry.

- **[S10] Apple Platform Security — Apple Pay component security / Payment authorization**  
  https://support.apple.com/guide/security/apple-pay-component-security-sec2561eb018/web  
  https://support.apple.com/guide/security/payment-authorization-with-apple-pay-secc1f57e189/web  
  Chứng minh: Secure Element/Secure Enclave/NFC/payment server roles; hard dependency for Apple Pay.

- **[S11] Apple Platform Security — Keychain data protection**  
  https://support.apple.com/guide/security/keychain-data-protection-secb0694df1a/web  
  Chứng minh: keychain encryption, Secure Enclave round trips, ACL evaluation, service-specific keychain classes.

- **[S12] Apple Platform Security — Keybags for Data Protection**  
  https://support.apple.com/guide/security/keybags-for-data-protection-sec6483d5760/web  
  Chứng minh: user/device/backup/escrow/iCloud backup keybags, SEP anti-replay/UID binding.

- **[S15] Apple Platform Security — Glossary / ECID**  
  https://support.apple.com/guide/security/glossary-sec93292bfa6/web  
  Chứng minh: ECID là 64-bit identifier unique cho processor và nonsecret.

- **[S16] Apple Platform Security — Secure software updates / Startup Disk Full Security**  
  https://support.apple.com/guide/security/secure-software-updates-secf683e0b36/web  
  https://support.apple.com/guide/security/startup-disk-security-policy-control-sec7d92dc49f/web  
  Chứng minh: personalized signatures, ECID binding, anti-rollback; khác activation.

- **[S19] Apple Platform Security — How iMessage sends and receives messages securely**  
  https://support.apple.com/guide/security/how-imessage-sends-and-receives-messages-sec70e68c949/web  
  Chứng minh: IDS/APNs/public key architecture và E2E encryption.

- **[S20] Apple Platform Security — FaceTime security**  
  https://support.apple.com/guide/security/facetime-security-seca331c55cd/web  
  Chứng minh: APNs/registered devices/identity certificates/shared secret/SRTP/E2E encryption.

- **[S21] Apple Developer — App Attest / Establishing your app’s integrity / Validating apps**  
  https://developer.apple.com/documentation/devicecheck/establishing-your-app-s-integrity.md  
  https://developer.apple.com/documentation/devicecheck/validating-apps-that-connect-to-your-server.md  
  Chứng minh: hardware-based key in Secure Enclave, Apple-certified attestation object, server validation model; không chứng minh consumer iServices dùng exact API này.

- **[S22] Apple Platform Security — Find My security / Secure keychain syncing**  
  https://support.apple.com/guide/security/find-my-security-sec6cbc80fd0/web  
  https://support.apple.com/guide/security/secure-keychain-syncing-sec0a319b35f/web  
  Chứng minh: offline finding key derivation/E2E/iCloud Keychain circle và device-specific iMessage keys.

### 13.2 Nghiên cứu/reverse engineering public và interoperability

- **[S13] Douglas J. Leith, “Device And User Identifiers In iPhone Network Traffic: Activation, Attestation And Anisette”, Trinity College Dublin technical report, 2026-11-02**  
  https://www.scss.tcd.ie/doug.leith/pubs/iphone_identifiers.pdf  
  Chứng minh: iOS 16.7.11 traffic; activation endpoints/fields/record; BAA certificates và identifiers; GrandSlam/App Store anisette provisioning; `adid` UDID binding; keychain token references. Hạn chế: một handset chính; activation của handset chính không được capture, activation capture là thiết bị thứ hai iPhone SE 2/iOS 18.5; một số endpoint/field suy từ binary analysis; một số payloads opaque; report nêu AI-assisted drafting.

- **[S14] libimobiledevice — mobileactivation service / libideviceactivation**  
  https://github.com/libimobiledevice/libimobiledevice/blob/master/include/libimobiledevice/mobileactivation.h  
  https://github.com/libimobiledevice/libideviceactivation  
  Chứng minh: service name `com.apple.mobileactivationd`, activation-state/info/session/activate APIs, host-side interoperability flow. Không dùng như hướng dẫn bypass.

- **[S18] mosen/macdocs — iOS Activation**  
  https://raw.githubusercontent.com/mosen/macdocs/master/source/DEP/ios-activation.rst  
  Chứng minh: format cũ của drmHandshake/deviceActivation và activation record; hữu ích lịch sử nhưng cũ, cần ưu tiên nguồn mới hơn.

- **[S23] Asahi Linux docs — Secure Enclave Processor notes**  
  https://asahilinux.org/docs/hw/soc/sep/  
  Chứng minh bổ sung/community: mailbox/OOI buffer model, SEP coprocessor/sepOS reverse-engineering notes. Độ tin cậy thấp hơn tài liệu Apple; chỉ dùng để hiểu boundary implementation.

### 13.3 macOS/Hackintosh — chỉ dùng để phân biệt phạm vi

- **[S16H] Dortania OpenCore Post-Install — Fixing iMessage and other services**  
  https://dortania.github.io/OpenCore-Post-Install/universal/iservices.html  
  Chứng minh cộng đồng: macOS/Hackintosh iServices gắn với SMBIOS/NVRAM identity fields MLB/ROM/SystemProductName/SystemSerialNumber/SystemUUID. Không phải tài liệu Apple, không suy ra iOS, và không được dùng làm hướng dẫn giả mạo.

- **[S17] OpenCore Post-Install PR #59 comment by vit9696**  
  https://github.com/dortania/OpenCore-Post-Install/pull/59  
  Chứng minh cộng đồng: validity detection không tuyến tính, thay đổi theo time/attempts/region và không thể biết chắc vì không phải Apple. Đây là lý do phải ghi UNKNOWN cho chính sách server.

### 13.4 Bằng chứng repo `UniXNU-picasso-kd439`

- **[R1] `drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp` lines 1-13, 30-104, 236-238**  
  Header và implementation: compatibility stubs for unencrypted developer Data; no hardware keybag/password protection; selector 14 synthetic handle; state-only DER; RFC3394 software wrapping; registry properties `HardwareKeyProtection=false`/`UnprotectedStorageOnly=true`; no user key bytes logged.

- **[R2] `drivers/AppleKeyStoreState/README.md` lines 7-21, 38-45**  
  Ghi rõ service chỉ phục vụ unprotected developer Data, “not authentication, keybag creation/loading, password protection”; persistent mode unencrypted; Protected Data unsupported; selectors 10/11 là software wrapping không claim hardware/passcode protection.

- **[R3] `package/PicassoKeyStore.cpp` lines 69-86, 96-104**  
  Publication log chứa `compatibility_stubs=1 software_wrap=1 hardware_protection=0`; device identity lấy từ `/chosen/unique-chip-id` + `/chosen/chip-id` chỉ khi policy unprotected hợp lệ.

- **[R4] `drivers/NativeAES/README.md` lines 8-11 và `drivers/NativeAES/NativeAES.cpp`**  
  NativeAES là `IOAESAccelerator` software-key AES-CBC, explicitly refuses hardware-key selectors; “does not emulate UID/GID keys, SEP or a Qualcomm crypto device”.

- **[R5] `scripts/make-picasso-adt.py` lines 129-130, 191-196**  
  `--unique-chip-id`/`--chip-id` seed XNU `IOPlatformUUID`; help text nói rõ “software identity seeds, not Apple silicon IDs”. Root properties chọn iPhone10,3 chỉ là identity cho userland/MobileGestalt, không phải Apple hardware proof.

- **[R6] `board.toml` lines 11-18, 157-191 + `scripts/prepare-picasso-ram-data.py` lines 37-47**  
  Target userland là iPhone10,3/16.7.16/20H392 (`d22ap`, chip `0x8015`, board `0x06`). `com.apple.mobileactivationd` được protected khỏi offline disable, nhưng `com.apple.mobile.keybagd` và `com.apple.mobile.lockdown` nằm trong offline disabled jobs; CommCenter/CommCenter helpers cũng disabled. Đây là baseline quan trọng khi phân loại local missing daemon.

---

## Kết luận cuối

Trục quyết định của iServices trên picasso là **hardware-backed provenance**, không phải khả năng boot userland iOS. `picasso` có thể tái tạo một phần giao diện local để nghiên cứu boot/UI/networking, nhưng nó đứng ngoài trust boundary mà Apple server được thiết kế để kiểm tra: Apple silicon manufacturing record → Secure Enclave SIK/SCRT → activation UIK/UCRT → runtime BAA/service certificates. Vì vậy kết luận thận trọng là:

- **Hard:** legitimate factory activation, Activation Lock compatibility, Apple Pay, Managed Device Attestation/App Attest, BAA-authenticated Private Relay token activation mode như đã quan sát, bất kỳ flow nào được chứng minh cần BAA/SEP chain.
- **Soft/local:** keychain-like storage hoặc crypto operations có thể chạy bằng software stubs để nghiên cứu, nhưng không tương đương bảo mật và không tạo server trust.
- **Unknown:** mức enforce chính xác của sign-in/basic operations cho iCloud, App Store, iMessage/FaceTime/Find My sau khi đã có activation trên thiết bị thật. Chỉ nên quyết định bằng controlled observation hợp pháp, không bằng phỏng đoán hoặc truyền thuyết Hackintosh.
