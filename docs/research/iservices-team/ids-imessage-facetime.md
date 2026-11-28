# IDS / iMessage / FaceTime trên iOS 16 và ý nghĩa cho `picasso`

Ngày nghiên cứu: 2026-11-27  
Phạm vi: chuyên sâu IDS/iMessage/FaceTime cho UniXNU-picasso-kd439 chạy userland iPhone X iOS 16.7.16 (`20H392`). Đây là phân tích kiến trúc và ranh giới tin cậy, **không phải** hướng dẫn vượt xác thực Apple, không né kiểm tra phía server, không hướng dẫn lấy/giả lập serial hoặc credential của thiết bị thuộc sở hữu người khác.

## Quy ước bằng chứng

- **[FACT]** — có nguồn công khai trực tiếp hoặc bằng chứng trong repo. Khi nguồn là reverse engineering hoặc cộng đồng, ghi rõ mức độ mạnh/yếu.
- **[INFERENCE]** — suy luận có căn cứ từ nhiều fact nhưng chưa được Apple xác nhận cho đúng phiên bản/cấu hình này.
- **[UNKNOWN]** — Apple không công khai, nguồn hiện có mâu thuẫn, hoặc chưa đo được trên `picasso`.

Các phát biểu về iOS 14/15/2019 chỉ được dùng để hiểu kiến trúc; việc còn đúng nguyên xi trên iOS 16.7.16 là **[INFERENCE]** trừ khi có bằng chứng iOS 16.

## Mục lục

1. [Kết luận thực dụng](#1-kết-luận-thực-dụng)
2. [Bản đồ kiến trúc](#2-bản-đồ-kiến-trúc)
3. [Luồng activation và registration](#3-luồng-activation-và-registration)
4. [Luồng iMessage gửi/nhận và push wakeup](#4-luồng-imessage-gửinhận-và-push-wakeup)
5. [Kiến trúc FaceTime signaling/media](#5-kiến-trúc-facetime-signalingmedia)
6. [Trust boundary: local userland vs Apple server vs hardware root](#6-trust-boundary-local-userland-vs-apple-server-vs-hardware-root)
7. [Quan hệ Apple ID, device identity, handle, push token, Secure Enclave](#7-quan-hệ-apple-id-device-identity-handle-push-token-secure-enclave)
8. [Lỗi activation điển hình và cách phân biệt bằng log hợp pháp](#8-lỗi-activation-điển-hình-và-cách-phân-biệt-bằng-log-hợp-pháp)
9. [Ý nghĩa cụ thể cho picasso](#9-ý-nghĩa-cụ-thể-cho-picasso)
10. [Checklist thí nghiệm an toàn theo độ khó](#10-checklist-thí-nghiệm-an-toàn-theo-độ-khó)
11. [Bảng component × role × dependency × picasso implication](#11-bảng-component--role--dependency--picasso-implication)
12. [Nguồn public và điều mỗi nguồn chứng minh](#12-nguồn-public-và-điều-mỗi-nguồn-chứng-minh)
13. [Các câu hỏi còn mở](#13-các-câu-hỏi-còn-mở)

---

## 1. Kết luận thực dụng

1. **iMessage/FaceTime không phải một daemon hay một plist đơn lẻ.** Đây là một chuỗi microservice: account/AuthKit (`appleaccountd`, `accountsd`, `akd`), device activation (`mobileactivationd`), push (`apsd`), identity/encryption (`identityservicesd`/IDS), message agent (`imagent` và các agent phụ), và call/media (`callservicesd`, `mediaserverd` trên iOS). **[FACT]**
2. **Có ít nhất ba mặt phẳng trust lồng nhau**: Apple Account authentication/2FA và anisette; device activation + push certificate/token; IDS registration gồm public keys/capabilities/push identity/validation data. Chỉnh entitlement hay cho daemon chạy chỉ giải quyết phần local plumbing, không tạo ra quyền được Apple server chấp nhận. **[FACT cho sự tồn tại các lớp; INFERENCE cho cách chia ranh giới]**
3. **Secure Enclave không phải chi tiết phụ.** Apple nói từ bản nâng cấp 2019 iMessage đã chuyển sang ECC và bảo vệ encryption keys bằng Secure Enclave; nghiên cứu mạng trên iPhone 8/iOS 16.7.11 còn quan sát activation có attestation của Secure Enclave keys và iMessage/FaceTime registration gửi push certificate/token cùng validation data opaque. `picasso` không có Apple Secure Enclave thật và hiện chỉ có keystore phát triển/software-only. Đây là blocker cấu trúc lớn nhất. **[FACT cho các quan sát; INFERENCE cho mức độ blocking vì định dạng validation-data và policy server không public]**
4. **Trên `picasso`, mốc đầu tiên đã có bằng chứng dương tính nhưng rất thấp**: log `v50` cho thấy binary gốc `imagent`, `identityservicesd`, `akd`, `appleaccountd`, `callservicesd` được exec. Điều này chứng minh launchd/dyld/trust-cache đi được tới mức spawn process, **không** chứng minh XPC đúng, keychain đúng, activation record tồn tại, APNs connected hay server chấp nhận. **[FACT]**
5. **Phone-number handle gần như không phải mục tiêu thí nghiệm hợp lý hiện tại.** Apple nói phone number được xác minh qua carrier network/SIM và có thể cần SMS; `picasso` đang disable CommCenter/CoreTelephony và chưa có baseband iOS. Một lộ trình hợp pháp duy nhất nên kiểm tra email-handle/Apple Account trước. **[FACT cho yêu cầu Apple và trạng thái repo; INFERENCE cho kết luận thí nghiệm]**
6. **Kết quả tối đa có thể chứng minh từng bậc** là: daemon chạy ổn định → local XPC/keychain không lỗi → network/time TLS hợp lệ → có activation/push identity hợp lệ → Apple Account sign-in thành công → IDS registration status thành công → nhận push token/topic → gửi/nhận message email-only giữa các tài khoản/thiết bị thuộc sở hữu người dùng → FaceTime signaling → media call. Không được nhảy từ “daemon chạy” sang “iServices hoạt động”. **[INFERENCE]**
7. **Dự đoán thực dụng**: xác suất cao là `picasso` có thể chứng minh được các bậc local/network và có thể một phần account sign-in, nhưng full IDS activation/message/FaceTime sẽ vướng device identity/attestation/server acceptance. Không có bằng chứng public rằng patch userland thuần túy có thể biến một Xiaomi SM7250 thành thiết bị Apple hợp lệ trong hệ thống IDS. **[INFERENCE/UNKNOWN]**

---

## 2. Bản đồ kiến trúc

### 2.1 Các lớp chính

```text
Settings/Messages/FaceTime UI
        |
        v
accountsd / appleaccountd / akd (Apple Account, AuthKit, GrandSlam/anisette)
        |
        +--> mobileactivationd / MobileActivation.framework
        |       -> Albert activation -> DeviceCertificate / activation record / UCRT
        |
        +--> securityd / keybagd / AppleKeyStore / Secure Enclave keys
        |
        v
apsd (Apple Push Service daemon)
        | persistent APNs connection, device/user push tokens, topic filters
        v
identityservicesd (IDS.framework + IDSFoundation)
        | registration, key directory lookup, E2E encryption/decryption, IDS transport
        +------------------------------+
        |                              |
        v                              v
imagent / IMCore pipeline       callservicesd / TelephonyUtilities
(Messages/iMessage)             (FaceTime call state)
        |                              |
        v                              v
BlastDoor / IMTransferAgent /    mediaserverd trên iOS
IMDPersistenceAgent             (avconferenced trên macOS;
(Messages parsing/storage)       media blobs, RTP/SRTP/ICE/STUN)
```

Sơ đồ là tổng hợp kiến trúc, không khẳng định mọi XPC đều trực tiếp như hình. Một số framework có thể được link vào process client thay vì chạy daemon riêng.

### 2.2 Vai trò ngắn của từng nhóm

- **Account/authentication**: Preferences/Settings và các daemon account xử lý Apple Account sign-in, 2FA, token/certificate phiên, machine identifier/anisette. `akd` là daemon của AuthKit; `appleaccountd` và `accountsd` xuất hiện trong userland iOS 16 và trong log `picasso`. **[FACT]**
- **Device activation**: `mobileactivationd`/MobileActivation.framework nói với `albert.apple.com`, nhận activation record và các certificate/device credentials. Trên iPhone được nghiên cứu, DeviceCertificate được dùng như “Client Push Certificate” và xuất hiện dưới tên `x-push-cert` trong registration iMessage/FaceTime. **[FACT từ Leith 2026, một thiết bị iOS 16.7.11; xem giới hạn nguồn]**
- **Push transport**: `apsd` giữ kết nối persistent tới APNs/courier, xác thực bằng device push identity và quản lý topic filters. iMessage dùng topic thường được gọi `com.apple.madrid`; FaceTime/ESS có topic `com.apple.ess` theo reverse engineering. **[FACT reverse engineering; UNKNOWN chi tiết hiện tại chính xác của protocol]**
- **Identity/encryption**: `identityservicesd`/IDS đăng ký public keys và capabilities, cache/lookup key của các handle, mã hóa/giải mã payload iMessage và đóng vai trò transport/signaling cho nhiều dịch vụ gồm FaceTime. **[FACT tổng quát; chi tiết nội bộ closed-source]**
- **Messages**: `Messages.app`/ChatKit/IMCore tạo thao tác người dùng; `imagent` xử lý account/service logic; BlastDoor parse dữ liệu không tin cậy; `IMTransferAgent` tải attachment; `IMDPersistenceAgent` ghi database và trigger notification/receipt. **[FACT cho pipeline iOS 14; INFERENCE còn đúng cấu trúc lớn trên iOS 16]**
- **FaceTime**: FaceTime UI → `callservicesd` quản lý call state và cầu nối IDS; `mediaserverd` trên iOS/`avconferenced` trên macOS chuẩn bị/handle audio-video streams; signaling đi qua IDS/APNs; media dùng RTP/SRTP và NAT traversal. **[FACT reverse engineering 2018/2019 + Apple Platform Security; INFERENCE cho chi tiết iOS 16]**

---

## 3. Luồng activation và registration

### 3.1 Device activation trước/dưới iServices

Theo nghiên cứu mạng của Douglas Leith trên iPhone 8 chạy iOS 16.7.11 và một activation capture bổ sung trên iPhone SE/iOS 18.5:

1. `mobileactivationd` thực hiện handshake/activation với `albert.apple.com`.
2. Activation request là một `ActivationInfoXML` có FairPlay signature và các trường device identity; binary còn import `SecKeyCreateAttestation`, tức activation có thành phần attestation Secure Enclave keys. **[FACT theo Leith; activation capture không phải cùng model/versions cho mọi trường, nên áp dụng cho iOS 16.7.16 là INFERENCE]**
3. Activation record chứa ít nhất:
   - `DeviceCertificate` do “Apple iPhone Device CA” cấp, valid vài năm; trên macOS được gọi “Client Push Certificate”; được quan sát gửi như `x-push-cert` trong registration iMessage/FaceTime.
   - `UniqueDeviceCertificate`/`UCRT` do FDRDC-UCRT-SUBCA cấp cho User Identity Key (UIK) trong Secure Enclave, valid ngắn hạn; certificate mang/chứng nhận identity phần cứng.
   - `AccountToken` và FairPlay key data. **[FACT theo Leith]**
4. `apsd` cần push identity/certificate hợp lệ để dùng APNs như transport. JJTech cũng mô tả client certificate do Albert cấp là điều kiện để connect APNs. **[FACT reverse engineering, không phải tài liệu Apple]**

**Ý nghĩa:** activation iMessage không bắt đầu ở Settings > Messages. Nó đứng trên device activation/push identity đã tồn tại. Nếu `picasso` chưa hoàn tất device activation hợp lệ, mọi lỗi phía trên đều là hệ quả. **[INFERENCE]**

### 3.2 Apple Account sign-in / AuthKit / anisette

1. Người dùng đăng nhập Apple Account bằng UI Settings hoặc khi bật Messages/FaceTime.
2. Apple Account có 2FA; Apple nói sign-in lần đầu trên thiết bị mới cần password và mã sáu số từ trusted device/trusted phone number. **[FACT Apple]**
3. AuthKit/`akd` nói với GrandSlam (`gsa.apple.com`) và dùng machine authentication/anisette headers. Leith quan sát:
   - `akd` và `adid` provisioning ra machine identifiers `X-Apple-I-MD-M`/`X-Apple-AMD-M` và OTP `X-Apple-I-MD`/`X-Apple-AMD`.
   - state provisioning trong `adi.pb` bound với UDID; nếu đổi UDID đọc được thì provisioning state không hoạt động.
   - các request Apple ID mang serial/UDID/account identifiers cùng các machine headers. **[FACT trên một iPhone 8/iOS 16.7.11; UNKNOWN liệu mọi chi tiết giống hệt 16.7.16]**
4. IDS authentication bắt đầu bằng credential/token từ Apple Account; reverse engineering của JJTech mô tả auth token được đổi lấy authentication certificate trước khi registration. **[FACT reverse engineering]**

### 3.3 APNs push identity và token

1. `apsd` mở/giữ kết nối persistent tới APNs courier. Reverse engineering NowSecure quan sát TLS tới `*-courier.push.apple.com:5223`, ALPN `apns-security-v3`/`apns-pack-v1`, và connect message có certificate/token/nonce/signature. **[FACT reverse engineering macOS 2021; UNKNOWN chi tiết đúng trên iOS 16]**
2. Sau khi connect, thiết bị có push token/address dùng để định tuyến. Token cho system service khác token scoped per-app mà app nhận qua UserNotifications API. **[FACT reverse engineering + tài liệu Apple về device token per-app]**
3. Client gửi filter/active state để chọn topic cần nhận; iMessage được mô tả là `com.apple.madrid`. **[FACT reverse engineering]**

### 3.4 IDS registration

Theo Apple Platform Security và reverse engineering:

1. Khi bật iMessage trên một device, device tạo encryption/signing key pairs. Public keys được gửi lên Apple Identity Service (IDS), gắn với phone number/email handle và APNs address. **[FACT Apple]**
2. Registration còn mang client capabilities và device/push identity. Reverse engineering gọi blob bổ sung là `validation-data`; JJTech nói đây là cơ chế Apple dùng để ngăn non-Apple devices và rằng nó phụ thuộc thông tin machine identity. Leith xác nhận field này xuất hiện trong iMessage/FaceTime registration nhưng opaque/chưa decode. **[FACT sự tồn tại; UNKNOWN format/điều kiện chính xác]**
3. Sau registration, device nhận identity/registration credential cho phép lookup key. Lookup một handle trả về danh sách device identities: public keys, push tokens/addresses và session token ngắn hạn. **[FACT reverse engineering]**
4. Email handles được xác minh qua confirmation link. Phone number được xác minh qua carrier network/SIM; một số network cần SMS. Phone verification cũng phục vụ FaceTime/iCloud, không chỉ iMessage. **[FACT Apple]**
5. Các service iMessage và FaceTime có registration riêng theo service type nhưng dùng nhiều nền tảng chung. **[FACT reverse engineering từ symbol/service types; chi tiết iOS16 UNKNOWN]**

**Không thể kết luận**: không có tài liệu Apple nào công khai đầy đủ định dạng validation-data hay policy server. Vì vậy câu “patch X sẽ pass activation” là không chứng minh được. **[UNKNOWN]**

---

## 4. Luồng iMessage gửi/nhận và push wakeup

### 4.1 Gửi message

Tổng hợp từ Apple Platform Security, Project Zero, NowSecure và JJTech:

1. User nhập trong Messages UI. Ở mức process, đường đi thường được reverse engineering là:
   `Messages.app -> imagent -> identityservicesd -> apsd`. **[FACT reverse engineering]**
2. Nếu recipient là phone number/email, client hỏi IDS để lấy public keys và APNs addresses của tất cả devices gắn với handle đó; nếu nhập tên, trước đó Contacts resolve sang các handle. **[FACT Apple]**
3. Message được mã hóa riêng cho từng receiving device. Apple mô tả cơ chế legacy/pre-PQ3:
   - tạo key/integrity tag cho plaintext;
   - mã hóa message bằng AES-CTR;
   - wrap per-message key bằng RSA-OAEP hoặc, từ iOS 13/iPadOS 13.1 trở lên, có thể ECIES;
   - ký bằng ECDSA với private signing key của sender.
   **[FACT Apple; chi tiết đúng implementation trên iOS 16 còn là closed-source]**
4. Mỗi ciphertext bundle được gửi qua APNs tới device tương ứng; metadata như timestamp/APNs routing không nằm trong E2E encryption. **[FACT Apple]**
5. Nếu vượt kích thước APNs hoặc có attachment, attachment được AES-CTR encrypt bằng random 256-bit key, upload lên iCloud; URI/key/hash được gửi trong iMessage E2E. **[FACT Apple]**
6. Message cũng được fan-out tới các device khác của chính sender, không chỉ recipient. **[FACT reverse engineering; phù hợp mô tả sync đa thiết bị của Apple]**

### 4.2 Nhận message và parse an toàn

Pipeline incoming trên iOS 14/macOS 11 theo Project Zero:

```text
apsd
  -> identityservicesd      (giải mã bằng local iMessage private key)
  -> imagent
  -> BlastDoor service      (parse/validate phần lớn dữ liệu không tin cậy)
  -> IMTransferAgent        (nếu có attachment, tải từ iCloud)
  -> BlastDoor              (xử lý plugin/preview data)
  -> IMDPersistenceAgent    (ghi messages DB, trigger notification)
  -> imagent                (gửi delivery receipt)
```

**[FACT cho iOS 14.3/macOS 11.1 theo Project Zero. INFERENCE rằng kiến trúc phân tách này vẫn tồn tại trên iOS 16, vì Apple giữ BlastDoor từ iOS 14 trở đi.]**

### 4.3 Push wakeup và offline queue

- `apsd` là điểm vào network. Một device có thể asleep/app Messages không chạy; APNs wakeup đưa payload vào system push pipeline rồi tới IDS/imagent. **[FACT kiến trúc; chi tiết power management iOS16 UNKNOWN]**
- Apple nói message bị xóa khỏi APNs sau khi delivered, nhưng khác push thường, iMessage có queue cho offline devices tới 30 ngày. **[FACT Apple]**
- Điều này giải thích vì sao “APNs connected” là điều kiện cần nhưng không đủ: push chỉ là transport; decryption/registration keys vẫn nằm ở IDS/local keychain. **[INFERENCE]**

### 4.4 PQ3 không áp dụng cho iOS 16.7.16

PQ3 chỉ bắt đầu rollout với iOS/iPadOS 17.4, macOS 14.4, watchOS 10.4. Do đó **không** dùng Kyber/PQ3 để mô tả iOS 16.7.16. Tuy nhiên blog PQ3 xác nhận từ nâng cấp 2019 Apple đã chuyển RSA sang ECC và bảo vệ encryption keys bằng Secure Enclave; điều này rất liên quan đến iOS 16. **[FACT Apple]**

---

## 5. Kiến trúc FaceTime signaling/media

### 5.1 Signaling native FaceTime

Theo slide BlackHat USA 2019 của Tao Huang/Tielei Wang, native FaceTime gồm ba thành phần chính:

- `FaceTime.app`: UI.
- `callservicesd`: quản lý call state, phản hồi UI events, làm cầu giữa media process và `identityservicesd`.
- `avconferenced` trên macOS / `mediaserverd` trên iOS: produce và handle audio/video streams.

Luồng gọi đi được mô tả:

1. FaceTime UI phát notification/action.
2. `callservicesd` xử lý start call.
3. `callservicesd` hỏi media process để lấy invitation data qua XPC (`conferenceGetInviteData` trong nghiên cứu cũ).
4. Media process trả về `MediaBlob` cấu hình audio/video và `SKEBlob` tham số encryption/decryption.
5. `callservicesd` đóng gói thêm và gửi cho `identityservicesd`.
6. `identityservicesd` đóng gói tiếp và chuyển cho `apsd`.
7. `apsd` serialize thành APS message, gửi qua Apple push infrastructure tới callee.
8. Callee đi ngược lại: `apsd -> identityservicesd -> callservicesd -> mediaserverd`, hiện UI incoming call.
9. Khi callee accept, quy trình tạo blobs và gửi accept ngược lại tương tự.

**[FACT reverse engineering 2019. Có bằng chứng `callservicesd` vẫn tồn tại trong iOS16 userland/repo log, nhưng exact selector/XPC/inner format trên 16.7.16 là UNKNOWN/INFERENCE.]**

### 5.2 Media path và cryptography

Apple Platform Security mô tả:

- FaceTime dùng APNs để establish initial connection tới registered devices.
- Qua Apple server infrastructure relay ban đầu, các devices dùng APNs notifications và STUN messages để verify identity certificates và establish shared secret cho session.
- Shared secret derive session keys cho media channels streamed bằng SRTP.
- SRTP packets dùng AES-256 Counter Mode và HMAC-SHA1.
- Sau initial connection/security setup, FaceTime dùng STUN và ICE để establish peer-to-peer nếu có thể.
- Group FaceTime dùng key establishment trên authenticity của IDS; session keys wrapped bằng AES-SIV và distributed bằng ECIES với ephemeral P-256 ECDH keys; membership changes re-key.

**[FACT Apple, không giới hạn phiên bản trong trang hiện tại; cần coi là mô tả kiến trúc tổng quát.]**

Project Zero/Philipp Hancke cho thấy native FaceTime về mặt lịch sử trao đổi signaling dạng SDP và media bằng RTP/SRTP; FaceTime không đơn giản là “WebRTC nguyên xi” trên native clients. **[FACT reverse engineering 2015/2018; không nên suy ra implementation hiện tại y hệt.]**

### 5.3 Tách signaling khỏi media khi đánh giá picasso

Một thiết bị có thể:

- registration FaceTime thành công nhưng không ring được vì push/topic sai;
- ring/signaling được nhưng accept fail vì media process/camera/audio/codec/network NAT không hoạt động;
- establish SRTP nhưng không có audio/video thật vì input/output hardware chưa port.

Vì vậy trên `picasso` phải đo ba kết quả riêng: **service registration**, **incoming/outgoing signaling**, **media path**. **[INFERENCE]**

---

## 6. Trust boundary: local userland vs Apple server vs hardware root

### 6.1 Những gì là client-side và có thể debug/hợp pháp sửa local

- Binary/dyld shared cache đúng iOS build, executable được trust-cache cho phép.
- launchd job/plist enabled hay disabled, Mach service registration, XPC reachability.
- private entitlements trong signed system binaries được AMFI/sandbox chấp nhận; process có quyền đọc protected MobileGestalt/keychain/APS/IDS interfaces hay không.
- sandbox profile cho từng daemon, container/data directories, ownership/mode của `/private/var`.
- keychain/keybag operations local, Data Protection state, device lock state.
- network reachability, DNS, route Wi-Fi, thời gian hệ thống/TLS validity.
- process crash/exception/resource limit, deadlocks giữa daemons.

Đây là phần userland/kernel-platform có thể đo và sửa hợp pháp trên phần cứng của mình. **[FACT theo kiến trúc local]**

### 6.2 Những gì nằm phía Apple server và không thể khắc phục chỉ bằng patch userland

- Albert có cấp activation record/DeviceCertificate hay không.
- Apple GrandSlam/Apple Account có chấp nhận password/2FA/device authentication/anisette hay không.
- APNs có cấp/duy trì push token và cho phép filter/send trên token đó hay không.
- IDS có chấp nhận registration, validation-data/absinthe signature, capabilities và handle bindings hay không.
- Apple risk/anti-abuse system có block/temporarily block account, handle, device identity hoặc yêu cầu customer support/customer code hay không.
- Carrier/SIM/SMS verification cho phone number.
- Key directory IDS thực sự publish keys cho handle và trả lookup/session token.

Patch plist/entitlement/daemon không thể “tạo” server-side acceptance. Tối đa nó giúp request được tạo đúng và đến server; quyết định cuối cùng là của Apple. **[FACT về mặt phẳng server; UNKNOWN policy chi tiết]**

### 6.3 Hardware root / Secure Enclave / FairPlay

- Apple nói từ 2019 iMessage encryption keys được bảo vệ bằng Secure Enclave. **[FACT Apple PQ3 blog]**
- Leith quan sát activation request chứa attestation của Secure Enclave keys; activation record có UCRT certifying UIK; BAA certificate chain có thể gắn nhiều hardware identifiers và được dùng trong anisette/machine authentication. **[FACT trên thiết bị nghiên cứu]**
- `picasso` không có Apple Secure Enclave Processor, không có SIK/UIK thật do Apple ghi trong manufacturing/activation chain. Adapter `AppleKeyStoreState` trong repo tự ghi: “No hardware keybag or password protection is implemented”, RFC 3394 software wrapping dùng public stable board identity, synthetic handle/no-op success là development-only. **[FACT repo]**
- Vì exact IDS validation-data opaque, không thể khẳng định 100% server luôn yêu cầu một attestation cụ thể nào. Nhưng kết hợp SEP-protected iMessage keys + activation attestation + push cert + opaque validation-data, kỳ vọng pass chỉ bằng software patch là rất thấp. **[INFERENCE]**

### 6.4 Hackintosh evidence nên hiểu đúng

Tài liệu Hackintosh/OpenCore cho thấy iServices phụ thuộc hardware identity/account risk ở mức thực nghiệm; đây là evidence cộng đồng không chính thức. Nó hữu ích để chứng minh **server-side validation tồn tại và không chỉ là local config**. Báo cáo này cố ý không tái hiện quy trình tạo/giả serial/MLB/ROM vì ranh giới pháp lý/đạo đức và vì đó không phải identity hợp lệ của Xiaomi. **[INFERENCE từ nguồn cộng đồng]**

---

## 7. Quan hệ Apple ID, device identity, handle, push token, Secure Enclave

| Khái niệm | Vai trò | Ai phát hành/kiểm soát | Ghi chú cho picasso |
|---|---|---|---|
| Apple Account / Apple ID | Account chủ sở hữu handles, trusted devices, iCloud/iServices | Apple account server; user chứng minh bằng password+2FA | Có thể dùng tài khoản thật của chính user, nhưng account hợp lệ không bù device identity không hợp lệ. |
| DSID/ADSID/auth tokens | Account identifiers/session tokens sau sign-in | Apple ID/GrandSlam/AMS | Không nên log hay publish giá trị. |
| UDID/serial/ECID/chip/board/MAC/IMEI/SEID | Hardware/device identifiers | Manufacturing + activation/attestation chain của Apple | `picasso` chỉ có Qualcomm identity và software seeds; không có Apple manufacturing identity thật. |
| DeviceCertificate / push certificate | Client push certificate cấp lúc activation, dùng cho APNs/IDS registration | Albert/Apple activation CA | Không có activation hợp lệ thì APNs/IDS registration thiếu nền. |
| UCRT/UIK/SIK | Secure Enclave identity keys/certs | Apple manufacturing/activation + SEP | Không thể tạo tương đương cryptographic trust trên SM7250. |
| BAA certificate | Attestation cert cho service-specific keys, machine authentication | Humbug/BAA | Quan sát trên iOS16.7.11; không có SEP chain thật thì không có cùng trust. |
| Push token / APNs address | Routing address của device/service trên APNs | APNs sau khi device connect | Cần APNs connect thành công; không tự chọn. |
| iMessage/FaceTime encryption/signing keys | E2E identity/message keys per device | Sinh local trên device, public halves đăng ký IDS | Apple nói encryption keys được SEP bảo vệ từ 2019; software-only key storage không tương đương. |
| Email handle | Alias người nhận, xác minh qua confirmation link | Apple account/IDS | Mục tiêu thực tế nhất cho picasso. |
| Phone-number handle | Alias gắn SIM/carrier | Carrier/SIM/SMS + Apple verification | Không khả thi hiện tại vì thiếu CoreTelephony/baseband/SMS. |
| validation-data / absinthe signatures | Proof/anti-abuse material trong registration | Client obfuscated frameworks + server validation | Format opaque; không patch/bypass; chỉ quan sát success/failure hợp pháp. |

---

## 8. Lỗi activation điển hình và cách phân biệt bằng log hợp pháp

Apple Support liệt kê các lỗi user-facing: “Waiting for activation”, “Activation unsuccessful”, “An error occurred during activation”, “Could not sign in, please check your network connection”, “Unable to contact the iMessage server. Try again.” Apple cũng nói cần network, đúng date/time, và trên iPhone cần SMS để activate phone number. **[FACT Apple]**

Những chuỗi đó không đủ phân loại root cause. Bảng dưới dùng log hợp pháp trên thiết bị của chính mình; không capture hay publish token/password/private key/handle đầy đủ.

| Triệu chứng/log pattern hợp pháp | Diễn giải mạnh nhất | Cách phân biệt tiếp |
|---|---|---|
| Binary không exec, exec fail, launchd không spawn, missing trust-cache/signature | Local packaging/trust/entitlement/launch policy | Kiểm tra `PICASSO_EXEC`, kernel AMFI/trust errors, exact path và job label. Server chưa liên quan. |
| Process spawn rồi crash/vòng restart; exception/corpse/resource limit | Local daemon incompatibility hoặc dependency vòng đời | Xem process còn sống không, crash reporter/kernel exception, XPC waits. Không phải server reject nếu chưa thấy request ra ngoài. |
| Sandbox deny, missing entitlement, XPC connection denied, protected MobileGestalt returns empty | Local signature/entitlement/sandbox boundary | Thường xuất hiện trước mọi network. Đây là lỗi local policy, không phải Apple ID sai. |
| `securityd`/keybag/AppleKeyStore selector unsupported, key operation error | Local Data Protection/keychain/keybag blocker | Nếu IDS/imagent không đọc/ghi được identity keys thì registration không đi tới server đúng cách. |
| Không có activation record/DeviceCertificate; apsd báo không copy được activation identity/push identity | Device activation/push identity layer | APNs/IDS sẽ fail downstream. Cần xác minh trạng thái activation hợp pháp, không giả certificate. |
| DNS/TCP/TLS timeout tới Apple, no route, TLS date error | Network/time layer | Nếu Safari/network khác cũng lỗi hoặc clock sai, không phải IDS reject. Sửa Wi-Fi/DNS/time trước. |
| Apple Account UI lỗi password/2FA/trusted device; akd/GrandSlam authentication error | Account authentication layer | Nếu chưa sign-in account, IDS registration không có auth cert. Kiểm tra account trên thiết bị Apple thật để loại trừ account lock. |
| Có sign-in nhưng `identityservicesd` log `Registration failed`, `Server denied registration`, HTTP/server status trong IDS | Server-side IDS/device validation rejection | Đây là ranh giới server. Không sửa bằng plist; chỉ có thể ghi nhận policy/identity blocker. |
| Error 31/absinthe, error 32/rate-limit, error 23/24 blocked, error 33 registration unsupported | Cộng đồng Hackintosh reverse-mapped các IDS errors; độ tin cậy thấp/trung bình | Chỉ nên dùng như gợi ý phân loại, không xem là tài liệu Apple. Error text hiện tại cần capture trên chính picasso. |
| Email activation được nhưng phone number không tick/activate | Phone-number verification layer riêng | Cần SIM/carrier/SMS. Trên picasso thiếu CommCenter/baseband nên đây là expected failure, không phải IDS chung. |
| APNs outbound connected nhưng không có inbound message/topic | Push filter/token/service binding layer | Cần chứng minh apsd connected + registration published APNs address; không đọc/publish token. |
| Message gửi fail nhưng lookup recipient thành công | Encryption/session/push fanout layer, không phải account sign-in đơn thuần | Phân biệt IDS lookup thành công vs per-device send failure/receipt failure. |
| FaceTime incoming không ring nhưng iMessage nhận được | FaceTime service registration/topic/signaling riêng | Kiểm tra registration FaceTime và callservicesd, không quy về APNs chung. |
| Ring/accept được nhưng không audio/video hoặc call drop ngay | Media/NAT/hardware path | Signaling đã qua. Kiểm tra mediaserverd/audio/camera/network ICE, không phải activation. |

### Cách log hợp pháp nên thực hiện

- Dùng unified logging nếu binary `log` có trong rootfs: lọc theo process/subsystem (`identityservicesd`, `imagent`, `apsd`, `akd`, `appleaccountd`, `mobileactivationd`, `callservicesd`) và giữ bản redacted. **Không** capture password, token, private key, full serial/UDID/IMEI, email/phone thật.
- Dùng kernel console hiện có (`PICASSO_EXEC`, exception, AMFI/sandbox/AKS instrumentation) vì rootfs hiện thiếu `launchctl` và một số tool chuẩn.
- Dùng trạng thái process/service và network counters/connection state, không MITM giải mã TLS Apple và không replay credential.
- Khi cần so sánh, dùng một thiết bị Apple thật thuộc sở hữu user làm control trên cùng mạng/tài khoản test; không trích credential của nó sang picasso.

---

## 9. Ý nghĩa cụ thể cho picasso

### 9.1 Bằng chứng repo hiện có

1. Userland target là iPhone10,3 iOS 16.7.16 build `20H392`; ADT chọn `iphone_identity`, nhưng `chip_id` board là SM7250 và `unique_chip_id` chỉ là seed phần mềm. Help text của `scripts/make-picasso-adt.py` (line 130) nói rõ các seed này “seed XNU IOPlatformUUID; software identity seeds, not Apple silicon IDs”. **[FACT repo]**
2. Log `build/v50-releaseproc/v50-ch40.log` có:
   - line 2350: exec `/System/Library/PrivateFrameworks/IMCore.framework/imagent.app/imagent`
   - line 2353: exec `/System/Library/PrivateFrameworks/IDS.framework/identityservicesd.app/identityservicesd`
   - line 2362: exec `/System/Library/PrivateFrameworks/AuthKit.framework/akd`
   - line 2365: exec `/usr/libexec/appleaccountd`
   - line 2396: exec `/System/Library/PrivateFrameworks/TelephonyUtilities.framework/callservicesd`
   **[FACT repo]**
3. Cùng log có `ApplePearlSEPDriver` match fail `e00002f0` quanh line 2419; hardware không có Apple SEP. **[FACT repo cho absence trong IOKit match]**
4. `identityservicesd` pid49 có line `Failed to send exception EXC_CORPSE_NOTIFY ... for pid 49` tại line 2509. Điều này gợi ý process có exception/corpse event nhưng không đủ xác định root cause hay final exit state. **[FACT hiện tượng; UNKNOWN nguyên nhân]**
5. `appleaccountd` vượt thread-count high watermark tại line 6366. Đây là warning resource, không tự nó chứng minh sign-in fail. **[FACT hiện tượng; UNKNOWN impact]**
6. Keystore adapter `drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp` tự mô tả development-only: không hardware keybag/password protection, software RFC3394 từ public board identity, synthetic system keybag handle. securityd có wrap/unwrap thành công trong log nhưng điều đó chỉ chứng minh ABI phần mềm chạy, không chứng minh security equivalence. **[FACT repo]**
7. `board.toml` hiện disable nhiều jobs liên quan radio/media, trong đó có CommCenter variants và `com.apple.avconferenced`; đồng thời runtime re-enable `bluetoothd`/`wifid`. Đây là cấu hình thí nghiệm dirty hiện tại, không nên xem là final product. **[FACT repo]**
8. Wi-Fi đã từng join/SSH trong một số image nhưng hiện có regression/investigation 5GHz. Không nên đánh giá activation khi network chưa ổn định. **[FACT repo/handoff]**

### 9.2 Bậc kết quả có thể chứng minh

| Bậc | Kết quả chứng minh được | Pass evidence tối thiểu | Không chứng minh |
|---|---|---|---|
| 0 | Binaries/frameworks tồn tại và đúng build | Exact paths trong SystemOS/dyld cache, hash/trust-cache hợp lệ | Chúng chạy đúng |
| 1 | Daemon spawn | `PICASSO_EXEC ok` cho từng process, PID ổn định | XPC/service hoạt động |
| 2 | Daemon survive không crash loop | Không exception/restart trong 5-10 phút, không resource explosion | Server reachable |
| 3 | Local XPC/account/keychain usable | Không sandbox/entitlement/keybag error; service lookup thành công | Apple chấp nhận device |
| 4 | Network/time hợp lệ | Wi-Fi route ổn định, DNS/TLS time đúng, Apple services reachable ở mức network | IDS auth success |
| 5 | Device activation/push identity present | activation record/DeviceCertificate state hợp lệ; apsd không báo thiếu identity | APNs token/IDS registration |
| 6 | APNs connected | apsd giữ connection và không auth-drop; push topic registration không lỗi | iMessage E2E hoạt động |
| 7 | Apple Account sign-in | UI/account state signed-in; akd/auth không lỗi; 2FA hoàn tất | IDS registration accepted |
| 8 | IDS registration query/status | registration status YES cho service; handle email xuất hiện/tick được | Có thể gửi/nhận message |
| 9 | iMessage send/receive | message test giữa các tài khoản/thiết bị của chính user delivered/received/receipt | FaceTime/media |
| 10 | FaceTime signaling | outgoing invite làm thiết bị user-owned khác ring và incoming ring trên picasso | Audio/video media thật |
| 11 | FaceTime media | SRTP/ICE established; audio/video thực hai chiều | production-quality call |

### 9.3 Blocker nhiều khả năng nhất, theo thứ tự

1. **Không có Apple Secure Enclave/hardware identity chain thật**: đây là blocker cấu trúc, không phải bug driver thông thường. **[INFERENCE mạnh]**
2. **Không có/chưa chứng minh device activation hợp lệ**: không thấy evidence activation record/DeviceCertificate; `mobileactivationd` chưa được chứng minh hoàn tất activation trên picasso. **[UNKNOWN/FACT absence of evidence]**
3. **Keybag/keychain chỉ là software compatibility**: có thể fail khi IDS/AuthKit cần key semantics/protection thật hoặc tạo keys không đúng token. **[INFERENCE]**
4. **Network/Wi-Fi chưa ổn định và thời gian/TLS**: phải loại trừ trước khi nói server reject. **[FACT repo state]**
5. **CommCenter/baseband/SMS absent**: phone-number handle không thể verify; không phải blocker cho email-only nhưng blocker cho trải nghiệm iPhone thật. **[FACT+INFERENCE]**
6. **Media stack incomplete và `avconferenced` disabled**: FaceTime signaling có thể được nghiên cứu riêng, nhưng full call còn cần audio/camera/codec/media process. **[FACT repo + INFERENCE]**
7. **Server risk/anti-abuse**: ngay cả khi local hoàn hảo, Apple vẫn có thể reject do nonstandard device identity. Đây là biến không kiểm soát được. **[FACT mặt phẳng server; UNKNOWN policy]**

---

## 10. Checklist thí nghiệm an toàn theo độ khó

Nguyên tắc: chỉ dùng phần cứng và Apple Account thuộc sở hữu người thực hiện; không nhập/cop y credential của thiết bị người khác; không patch validation-data; không MITM/replay server authentication; redact mọi identifier trước khi lưu công khai.

| Mức | Thí nghiệm an toàn | Pass/fail evidence | Diễn giải |
|---|---|---|---|
| Dễ 1 | Inventory tĩnh: exact paths `IDS.framework`, `IMCore.framework`, `ApplePushService.framework`, `AuthKit.framework`, `TelephonyUtilities.framework`, launchd plists/jobs | Có binary/plist, signature/trust-cache hợp lệ | Nếu thiếu thì không đến mức runtime; không nói gì về server. |
| Dễ 2 | Boot baseline không đổi config iServices; ghi `PICASSO_EXEC` và process survival | Process spawn và survive | Tách spawn khỏi function. Nếu crash ngay, dừng ở local daemon. |
| Dễ 3 | Đo XPC/service errors và sandbox/entitlement denials | Không deny lặp lại; không unresolved Mach services | Lỗi local boundary. Không test account cho tới khi sạch. |
| Trung 4 | Kiểm tra keychain/keybag semantics bằng hành vi hệ thống hợp pháp: securityd/IDS/imagent không báo unsupported key operation | Không AKS/keybag errors trong khi service được gọi | Nếu fail, blocker là local secure storage trước server. |
| Trung 5 | Network baseline: Wi-Fi join ổn định, IP/DNS/default route, clock đúng; kiểm tra outbound tới Apple ở mức connection không nội dung | Kết nối ổn định, không TLS time errors | Nếu fail, không kết luận activation. |
| Trung 6 | Xác minh trạng thái device activation/push identity ở mức tồn tại/hợp lệ, không trích xuất private key/cert | activation record/DeviceCertificate state present; apsd không thiếu identity | Nếu absent, IDS/APNs downstream expected fail. |
| Trung 7 | Apple Account sign-in bằng account test của chính user, hoàn tất 2FA trên trusted device thật | Account stable signed-in; akd không lặp lỗi auth | Nếu fail trên picasso nhưng thành công trên Apple device cùng account/network, nghi local device authentication/anisette. |
| Khó 8 | Bật iMessage chỉ với email handle; quan sát registration status/log redacted | Registration status YES cho email/service iMessage | Nếu server denied sau khi network/account đã chứng minh tốt, đây là server/device validation boundary. |
| Khó 9 | APNs/push proof: apsd connected, filter/topic không lỗi; inbound push test hệ thống hợp pháp nếu có | Push wakeup/ingress được ghi nhận không lộ token | Phân biệt registration key directory và push transport. |
| Khó 10 | Message test hai chiều giữa picasso và một Apple device/account test do user sở hữu | Delivered + received + receipt | Chỉ khi pass mới nói iMessage end-to-end hoạt động. |
| Rất khó 11 | FaceTime signaling-only: outgoing invite làm Apple device user-owned ring; incoming invite làm picasso ring | Ring/decline/accept signaling events | Có thể pass/fail độc lập với media. |
| Rất khó 12 | FaceTime audio/video call ngắn | SRTP/ICE established + media thực | Cần audio/camera/network NAT; fail ở đây không phủ nhận signaling pass. |

**Không nên làm:** brute-force serial, copy validation data/certificate/private key từ thiết bị khác, dùng tài khoản không phải của mình, spam registration attempts, hoặc cố tạo server-side acceptance. Ngoài rủi ro pháp lý/an ninh, các hành vi đó còn làm nhiễu kết quả bằng rate-limit/account block. **[INFERENCE phòng ngừa]**

---

## 11. Bảng component × role × dependency × picasso implication

| Component | Role | Local dependency | Server dependency | Picasso implication |
|---|---|---|---|---|
| `Settings/Preferences` | Apple Account sign-in UI, bật iMessage/FaceTime | UI frameworks, accounts XPC | Apple account/2FA | UI có thể hiện nhưng auth backend chưa chắc hoạt động. |
| `accountsd` | Account database/broker | containers/accounts DB, XPC | account tokens | Spawned trong log; cần survival/sign-in test. |
| `appleaccountd` | AppleAccount framework daemon | account/keychain/akd | GrandSlam/Apple ID | Spawned nhưng thread watermark cần theo dõi. |
| `akd` (`AuthKit.framework`) | SRP/2FA/auth tokens, anisette/signing services | adid/ADI, keychain, network | `gsa.apple.com`/GrandSlam | Critical cho sign-in; server-side validation khó vượt. |
| `adid`/ADI library | Machine IDs/OTP provisioning | protected UDID, FairPlay driver, `adi.pb` | provisioning servers | Không có Apple hardware identity thật; không nên giả lập. |
| `mobileactivationd` | Device activation | MobileGestalt protected keys, SEP attestation, network | Albert activation | Chưa có evidence activation hoàn tất; blocker nền. |
| Albert activation record/DeviceCertificate | Push/client device identity | secure storage/activation state | Apple activation CA | Không patch userland tạo hợp lệ; cần chứng minh presence. |
| `apsd` | Persistent APNs transport | push cert/key, network, topic filter state | APNs courier/token issuance | Necessary cho mọi iMessage/FaceTime ingress/egress. |
| APNs courier | Bidirectional push routing | n/a | Apple server | Server-controlled; không sửa bằng local config. |
| `identityservicesd` + IDS/IDSFoundation | registration, key lookup, E2E, IDS transport | account auth cert, keychain/SEP keys, apsd, network | IDS registration/validation | Spawned; exception hint cần điều tra; server acceptance uncertain. |
| `imagent` | iMessage account/service agent | IDS XPC, BlastDoor, IM services | indirect via IDS/APNs | Spawned; spawn không đủ. |
| `Messages.app`/ChatKit | User UI | imagent/IMCore, contacts | none directly | Chỉ test sau khi agent/registration tốt. |
| BlastDoor service | Sandboxed parse untrusted message/plugin data | sandbox/profile, XPC | none | Quan trọng cho nhận message; thiếu/crash làm pipeline fail local. |
| `IMTransferAgent` | Attachment download/upload handling | network/iCloud credentials | iCloud attachment storage | Chỉ cần cho attachment, không cho text cơ bản. |
| `IMDPersistenceAgent` | messages DB persistence/notification/receipt | data containers, SpringBoard/notify | indirect | Không liên quan server acceptance nhưng cần UX. |
| `callservicesd` | FaceTime call state/IDS bridge | TelephonyUtilities, media process, IDS | indirect | Spawned trong log; cần signaling test. |
| `mediaserverd` (iOS) | media capture/render/streams | audio/camera/codec/IOSurface/network | none directly | Đã chạy cho media system, nhưng audio/camera port incomplete; media call khó. |
| `avconferenced` | Conference daemon; macOS primary, cũng có job trong iOS userland | AVConference/IDSFoundation | none directly | Hiện bị disable trong board; unknown mức cần thiết trên iOS16 native FaceTime. |
| `securityd`/keychain | identity/key/token storage | AppleKeyStore/keybag/Data Protection | none directly | Adapter software-only là điểm yếu cấu trúc. |
| `keybagd`/AppleKeyStore | keybag/data protection operations | hardware/SEP normally; adapter here | none | ABI có thể pass một số operation nhưng không tương đương trust. |
| Secure Enclave/SIK/UIK/UCRT | hardware identity/attestation/key protection | Apple silicon SEP | Apple manufacturing/BAA/activation chain | Absent on Xiaomi; biggest structural blocker. |
| `CommCenter`/CoreTelephony | carrier/SIM/phone number path | baseband driver/modem | carrier/SMS verification | Disabled/absent; phone handle không khả thi hiện tại. |
| `wifid`/configd/nsurlsessiond | network reachability | WCN3990 driver, route/DNS | Apple endpoints over Internet | Phải ổn định trước mọi test server. |

---

## 12. Nguồn public và điều mỗi nguồn chứng minh

### Nguồn Apple chính thức

1. **Apple Platform Security — iMessage security overview**  
   URL: https://support.apple.com/guide/security/imessage-security-overview-secd9764312f/web  
   Chứng minh: device generates encryption/signing key pairs; public keys gửi lên IDS và gắn phone/email cùng APNs address; thêm devices/handles vào directory; email verification; phone verification qua carrier/SIM/SMS. **[Nguồn mạnh, không tiết lộ implementation daemon]**

2. **Apple Platform Security — How iMessage sends and receives messages securely**  
   URL: https://support.apple.com/guide/security/how-imessage-sends-and-receives-messages-sec70e68c949/web  
   Chứng minh: lookup public keys/APNs addresses; per-device encryption; RSA-OAEP hoặc ECIES từ iOS 13; APNs delivery; metadata không E2E; attachment encrypted upload iCloud; offline queue tới 30 ngày. **[Nguồn mạnh, published 2022]**

3. **Apple Platform Security — FaceTime security**  
   URL: https://support.apple.com/guide/security/facetime-security-seca331c55cd/web  
   Chứng minh: APNs initial connection; relay ban đầu; STUN/ICE; identity certificates/shared secret; SRTP AES-256 CTR + HMAC-SHA1; group FaceTime key establishment dựa trên IDS authenticity. **[Nguồn mạnh]**

4. **Apple Security Research — iMessage with PQ3**  
   URL: https://security.apple.com/blog/imessage-pq3/  
   Chứng minh: PQ3 rollout từ iOS 17.4 nên không áp dụng trực tiếp cho iOS 16.7.16; quan trọng hơn, Apple nói nâng cấp 2019 đã chuyển RSA→ECC và bảo vệ encryption keys bằng Secure Enclave. **[Nguồn mạnh]**

5. **Apple Platform Security — BlastDoor for Messages and IDS**  
   URL: https://support.apple.com/guide/security/blastdoor-for-messages-and-ids-secd3c881cee/web  
   Chứng minh: BlastDoor có từ iOS 14/iPadOS 14/macOS 11/watchOS 7, cô lập/parse/transcode/validate untrusted data trong Messages/IDS. **[Nguồn mạnh]**

6. **Apple Support — If you can’t turn on or sign in to iMessage or FaceTime**  
   URL: https://support.apple.com/en-us/119859  
   Chứng minh: user-facing activation errors; yêu cầu network, đúng date/time, SMS cho phone number trên iPhone. **[Nguồn mạnh nhưng chỉ troubleshooting mức user]**

7. **Apple Platform Security — Apple Account security overview**  
   URL: https://support.apple.com/guide/security/apple-account-security-secbd5822138/web  
   Chứng minh: 2FA cho Apple Account, trusted device/phone number và account protection/rate limiting tổng quát. **[Nguồn mạnh]**

8. **Apple Developer — TN2265 Troubleshooting Push Notifications**  
   URL: https://developer.apple.com/library/archive/technotes/tn2265/_index.html  
   Chứng minh: hệ thống tạo persistent network connection tới push service shared bởi push-capable apps; device token được APNs sinh. **[Nguồn Apple, legacy nhưng vẫn hữu ích cho persistent connection]**

### Reverse engineering / academic sources

9. **Douglas J. Leith, “Device And User Identifiers In iPhone Network Traffic: Activation, Attestation And Anisette”, technical report 2026-11-02**  
   URL: https://www.scss.tcd.ie/Doug.Leith/pubs/iphone_identifiers.pdf  
   Chứng minh trên iPhone 8/iOS 16.7.11 và capture bổ sung: `mobileactivationd`/Albert endpoints; activation request có FairPlay signature + Secure Enclave attestation imports; activation record/DeviceCertificate/UCRT/AccountToken; `x-push-cert`/`ptkn` trong iMessage/FaceTime registration; validation-data opaque; akd/adid/anisette, UDID binding, BAA/SEP chain. **[Nguồn rất giá trị và gần phiên bản target, nhưng một handset/một build; activation capture một phần từ iOS 18.5 và suy luận từ binaries]**

10. **Project Zero, “A Look at iMessage in iOS 14” (2021)**  
    URL: https://projectzero.google/2021/01/a-look-at-imessage-in-ios-14.html  
    Chứng minh: incoming pipeline `apsd -> identityservicesd -> imagent -> BlastDoor -> IMTransferAgent -> IMDPersistenceAgent`; BlastDoor sandbox và process separation trên iOS 14.3/macOS 11.1. **[Reverse engineering chất lượng cao; không phải iOS16]**

11. **NowSecure, “Reverse Engineering iMessage: Leveraging the Hardware to Protect the Software” (2021)**  
    URL: https://www.nowsecure.com/blog/2021/01/27/reverse-engineering-imessage-leveraging-the-hardware-to-protect-the-software/  
    Chứng minh: outgoing chain `Messages.app -> imagent -> identityservicesd -> apsd`; apsd network role; APNs courier TLS/ALPN/client certificate/public token ở thời điểm nghiên cứu; hardware identity là yếu tố bảo vệ protocol. **[Reverse engineering chất lượng trung/cao; macOS-focused]**

12. **JJTech, “iMessage, explained” (updated 2023-08-03)**  
    URL: https://jjtech.dev/reverse-engineering/imessage-explained/  
    Chứng minh: APNs bidirectional, push token/topic/filter, `com.apple.madrid`, Albert certificate cần cho APNs; IDS registration flow auth token→certificate→public key/capabilities registration; validation-data tồn tại và server-side anti-non-Apple-device role; lookup trả public key/push token/session token. **[Reverse engineering hiện đại, chi tiết; không phải tài liệu Apple và có liên quan công cụ reimplementation nên cần đọc thận trọng]**

13. **Tao Huang/Tielei Wang, BlackHat USA 2019, “Towards Discovering Remote Code Execution Vulnerabilities in Apple FaceTime”**  
    URL: https://i.blackhat.com/USA-19/Thursday/us-19-Huang-Towards-Discovering-Remote-Code-Execution-Vulnerabilities-In-Apple-FaceTime.pdf  
    Chứng minh: process decomposition FaceTime.app/callservicesd + avconferenced(macOS)/mediaserverd(iOS); invitation MediaBlob/SKEBlob; path qua identityservicesd/apsd/Apple server và reverse path; các message types invitation/accept/decline/cancel/end. **[Reverse engineering chất lượng cao cho 2019; không đại diện đầy đủ iOS16]**

14. **Project Zero, “Adventures in Video Conferencing Part 2: Fun with FaceTime” (2018)**  
    URL: https://projectzero.google/2018/12/adventures-in-video-conferencing-part-2.html  
    Chứng minh: FaceTime native dùng signaling SDP và RTP/SRTP; media encryption trong AVConference; chi tiết streams/SSRC/keys. **[Reverse engineering cũ; hữu ích cho media architecture, không chứng minh process iOS16]**

15. **Philipp Hancke/webrtcHacks, “Facetime doesn’t face WebRTC” (2015)**  
    URL: https://webrtchacks.com/facetime-decode/  
    Chứng minh: blackbox network architecture FaceTime, NAT/firewall ports và khác biệt với WebRTC thời đó. **[Nguồn lịch sử; chỉ dùng bối cảnh]**

16. **Garman et al., “Dancing on the Lip of the Volcano: Chosen Ciphertext Attacks on Apple iMessage” (USENIX Security 2016)**  
    URL: https://files.usenix.org/s3fs-public/cdn/sec16_paper_garman.pdf  
    Chứng minh: mô tả cũ về Messages/imagent/identityservicesd/apsd, IDS/ESS directory, APNs transport và attachment qua iCloud. **[Academic nhưng iOS 6/8/9 rất cũ; chỉ dùng xác nhận kiến trúc lâu đời]**

17. **Shindan/RandoriSec process knowledge base**  
    identityservicesd: https://kb.shindan.io/kb/ios/processes/daemons/identityservicesd/  
    imagent: https://kb.shindan.io/kb/ios/processes/daemons/imagent/  
    apsd: https://kb.shindan.io/kb/ios/processes/daemons/apsd/  
    mobileactivationd: https://kb.shindan.io/kb/ios/processes/daemons/mobileactivationd/  
    Chứng minh: exact paths và run-as của các daemon trên iOS. **[Forensic community source; dùng xác nhận paths, không dùng làm protocol authority]**

18. **Dortania OpenCore Post-Install — Fixing iMessage and other services**  
    URL: https://dortania.github.io/OpenCore-Post-Install/universal/iservices.html  
    Chứng minh: trong thực nghiệm Hackintosh, iServices phụ thuộc hardware identity values và account/server acceptance; hữu ích như evidence cộng đồng về server validation. **[Không phải Apple; báo cáo này không tái hiện hướng dẫn tạo/giả identity]**

19. **Apple OSS Distributions organization / xnu**  
    URL: https://github.com/apple-oss-distributions/ và https://github.com/apple-oss-distributions/xnu  
    Chứng minh: Apple công khai XNU và nhiều thành phần Darwin nhưng IDS/IMCore/AuthKit/ApplePushService là private frameworks trong dyld cache; chưa tìm thấy source công khai chính thức cho chúng. Vì vậy process internals phải dựa vào reverse engineering. **[Absence-of-source evidence, không chứng minh tuyệt đối]**

### Bằng chứng repo nội bộ

20. `board.toml` — cấu hình target iOS16.7.16, disabled jobs, persistent unprotected developer Data, software identity.
21. `drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp` — keystore compatibility implementation và disclaimer development-only.
22. `scripts/make-picasso-adt.py` — `unique-chip-id` chỉ là software identity seed, not Apple silicon ID.
23. `build/v50-releaseproc/v50-ch40.log` — evidence các daemon spawn, `ApplePearlSEPDriver` match fail, `identityservicesd` exception hint, `appleaccountd` thread watermark.
24. `docs/keystore-state-investigation.md` — lịch sử thiết kế keystore adapter và giới hạn “does not claim to implement secure storage or a working keychain”.
25. `docs/commcenter-startup-investigation.md` — lý do disable CommCenter/CoreTelephony trong bring-up.

---

## 13. Các câu hỏi còn mở

1. **Exact semantics của IDS `validation-data` trên iOS 16.7.16 là gì?** Public sources xác nhận nó tồn tại nhưng không decode đầy đủ; không biết chính xác khi nào nó gắn SEP attestation, FairPlay/absinthe, hay machine identifiers. **[UNKNOWN]**
2. **iOS 16.7.16 yêu cầu những key nào thật sự nằm trong Secure Enclave token, và đường nào chỉ cần software keychain?** Apple xác nhận encryption keys được SEP bảo vệ từ 2019, nhưng granularity/key classes cụ thể là closed-source. **[UNKNOWN]**
3. **`identityservicesd` pid49 trên picasso exception vì lý do gì?** Cần crash/log hợp pháp để biết missing Mach service, keychain, entitlement, config hay network. **[UNKNOWN]**
4. **`avconferenced` trên iOS16 là required, optional, hay legacy/secondary so với `mediaserverd`?** Nghiên cứu 2019 nói iOS media là `mediaserverd`; board hiện disable `avconferenced`, nhưng exact process ownership trong iOS16 cần evidence. **[UNKNOWN]**
5. **Có thể đạt Apple Account sign-in local mà không có anisette/device identity chuẩn không?** Server response thực nghiệm trên picasso chưa có; không thể suy từ daemon spawn. **[UNKNOWN]**
6. **Email-only iMessage có khác phone-number activation đủ để bỏ qua carrier/SMS không?** Apple cho phép email handles, nhưng liệu server policy hiện tại có yêu cầu phone-number verified cho một số account/region không là unknown. **[UNKNOWN]**
7. **Mức nào của APNs hoạt động nếu DeviceCertificate/activation record absent nhưng TLS tới courier thành công?** TLS handshake network-level không đồng nghĩa APNs application-layer authentication. **[UNKNOWN/INFERENCE]**
8. **Policy anti-abuse hiện tại của Apple đối với non-Apple/nonstandard hardware identity là gì?** Không có public authoritative answer; Hackintosh evidence chỉ là proxy và thay đổi theo thời gian/account risk. **[UNKNOWN]**
9. **Có bao nhiêu daemon phụ của pipeline hiện bị offline-disabled trong board dirty hiện tại?** Cần inventory động theo image thử nghiệm cụ thể; không nên dùng board hiện tại như truth cuối cùng. **[UNKNOWN cho runtime cụ thể]**
10. **Nếu IDS registration không bao giờ pass, có giá trị nghiên cứu nào vẫn còn?** Có: kiến trúc process, XPC, keychain semantics, push/network boundary, BlastDoor pipeline và FaceTime media local đều có thể nghiên cứu/phát triển độc lập mà không vi phạm server trust. **[INFERENCE]**

---

## Kết luận cuối

Mục tiêu hợp lý cho `picasso` không nên là “bật iMessage bằng mọi giá”, mà là **chứng minh ranh giới từng bậc bằng evidence sạch**. Trong thực tế, daemon spawn đã có evidence ban đầu; các bậc tiếp theo đáng giá là process survival, keychain/XPC, network/time, activation/push identity và Apple Account sign-in. Bất kỳ server denial nào sau đó phải được ghi nhận như ranh giới trust của Apple, không phải bug có thể vá bằng plist. Với thiếu Apple Secure Enclave/manufacturing identity, full iMessage/FaceTime activation trên Xiaomi `picasso` hiện là **rất khó/không chắc khả thi hợp pháp**, nhưng chính xác điểm dừng vẫn là câu hỏi thực nghiệm nếu giữ đúng ranh giới an toàn và không né xác thực.
