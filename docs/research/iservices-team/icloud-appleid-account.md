# Apple ID / iCloud / account / push / sync trên iOS 16 và ý nghĩa cho picasso

Ngày: 2026-11-27  
Phạm vi: kiến trúc đăng nhập Apple Account/Apple ID, iCloud sync, APNs và trust boundary liên quan. Không trùng phạm vi chuyên sâu iMessage/IDS, App Store hay SEP/attestation; các phần đó chỉ được nhắc ở điểm tiếp giáp.  
Phương pháp: chỉ đọc repo, log/artifact hiện có và nguồn public; không thao tác thiết bị, không patch kernel/driver/boot image, không thu thập credential.

Phiên bản evidence: target picasso là iOS **16.7.16/20H392**; measurement Leith gần nhất là iPhone8/iOS **16.7.11/20H360**; entitlement `appleaccountd` được trích từ iOS **18** chỉ để tham khảo vai trò; các trang Apple Platform Security/Deployment là tài liệu current khi truy cập, không phải snapshot iOS16.

> Thuật ngữ: Apple hiện gọi là **Apple Account**, nhưng iOS 16 và nhiều binary/protocol vẫn dùng **Apple ID**. Bài này dùng cả hai tùy ngữ cảnh.

## Mục lục

1. [Kết luận nhanh](#kết-luận-nhanh)
2. [Baseline picasso từ repo](#baseline-picasso-từ-repo)
3. [Kiến trúc đăng nhập Apple ID/iCloud trên iOS 16](#kiến-trúc-đăng-nhập-apple-idicloud-trên-ios-16)
4. [Nhóm service iCloud và ma trận khả thi](#nhóm-service-icloud-và-ma-trận-khả-thi)
5. [Trust boundary: cái gì patch được, cái gì không](#trust-boundary-cái-gì-patch-được-cái-gì-không)
6. [Failure modes và cách đọc log hợp pháp](#failure-modes-và-cách-đọc-log-hợp-pháp)
7. [Thứ tự chứng minh kết quả trên picasso](#thứ-tự-chứng-minh-kết-quả-trên-picasso)
8. [Checklist thí nghiệm an toàn theo độ khó](#checklist-thí-nghiệm-an-toàn-theo-độ-khó)
9. [Nguồn và giá trị chứng minh](#nguồn-và-giá-trị-chứng-minh)
10. [Câu hỏi còn mở và kết luận thực dụng](#câu-hỏi-còn-mở-và-kết-luận-thực-dụng)

Quy ước:

- **FACT**: có bằng chứng trực tiếp từ repo hoặc nguồn được trích dẫn.
- **INFERENCE**: suy luận từ nhiều fact; cần thí nghiệm xác nhận.
- **UNKNOWN**: chưa đủ bằng chứng; không nên quy hoạch dựa trên giả định này.

---

## Kết luận nhanh

1. **FACT + INFERENCE:** đăng nhập Apple ID native trên iOS 16 không chỉ là “nhập password rồi nhận cookie”. Nó là chuỗi nhiều lớp: activation/device certificate trước đó, AuthKit/`akd` nói GrandSlam/SRP, 2FA phía server, anisette do `adid`/ADI tạo, rồi token được `accountsd`/`appleaccountd`/các service daemon tiêu thụ. Một daemon chạy được không đồng nghĩa sign-in được.
2. **FACT:** picasso hiện đã launch được một phần account stack trong log v50: `accountsd`, `akd`, `appleaccountd`, `CloudKeychainProxy`, `CircleJoinRequested`, `cloudpaird` (`build/v50-releaseproc/v50-ch40.log`, các vùng 2320-2342 và 2358-2368). Nhưng `com.apple.bird`, `com.apple.backupd`, `com.apple.nanobackupd`, `com.apple.syncdefaultsd`, `com.apple.mobile.keybagd` và `com.apple.mobile.lockdown` nằm trong `offline_disabled_jobs` (`board.toml:161-213`), còn user data là “unencrypted developer storage; does not claim keybag/password support” (`board.toml:324-331`).
3. **FACT:** activation record iPhone thật chứa DeviceCertificate, UniqueDeviceCertificate/UCRT, AccountToken và FairPlayKeyData. Public evidence về activation request/attestation fields là hỗn hợp giữa measurement iOS16 và phân tích request mẫu ở đời/OS khác, nhưng nhất quán ở điểm server kiểm chứng hardware/attestation material. APNs Connect message cũng mang device certificate, push token và signature. Đây là gate server-side, không thể thay bằng việc chỉnh plist hay entitlement trong userland. [S8][S9]
4. **INFERENCE:** thứ tự blocker nhiều khả năng trên picasso là: network/userland chưa ổn định → thiếu activation record/device certificate hợp lệ → thiếu anisette/ADI provisioning hợp lệ → thiếu keybag/data protection đúng chuẩn cho keychain và token an toàn → cuối cùng mới là bugs của từng sync daemon. Do đó không nên bắt đầu bằng iCloud Photos/Backup/Keychain.
5. **INFERENCE:** một số service CloudKit/iCloud có thể không cần push để “sync lần đầu” nếu account session hợp lệ; push chủ yếu làm sync kịp thời và wake-up. Nhưng sign-in native, APNs, Find My, iCloud Keychain/escrow và activation-lock-adjacent flows có server-side device validation mạnh hơn nhiều.

---

## Baseline picasso từ repo

### Image/userland và identity

- **FACT:** project dùng userland iPhone10,3 iOS **16.7.16 / 20H392**, device class `d22ap`, chip ID `0x8015` trong cấu hình IPSW (`board.toml:9-17`). Kernel backend là Darwin 23/21H461 theo mô tả board.
- **FACT:** ADT builder trình bày identity `iPhone10,3`/`D22` cho userland, nhưng compatible thật vẫn là `xiaomi,picasso`/`qcom,lito`; `--unique-chip-id` và `--chip-id` được mô tả rõ là **software identity seeds, not Apple silicon IDs** (`scripts/make-picasso-adt.py:125-136`, `176-214`).
- **FACT:** `persistent_data` + `unprotected_developer_data` được ghi chú là “Unencrypted developer Data” và “does not claim keybag/password support” (`board.toml:324-331`). Boot args có `picasso-aks-state=1` với chú thích “State queries only for unprotected developer Data; no keybag/key operations” (`board.toml:288-295`).

### Trạng thái daemon hiện tại

- **FACT:** `offline_disabled_jobs` hiện bao gồm `com.apple.backupd`, `com.apple.bird`, `com.apple.nanobackupd`, `com.apple.syncdefaultsd`, `com.apple.mobile.keybagd`, `com.apple.mobile.lockdown`, nhiều CommCenter/location/Bluetooth/photo-analysis jobs và watchdog (`board.toml:161-213`).
- **FACT:** script seed data cấm disable một nhóm protected jobs gồm `com.apple.apsd`, `com.apple.nsurlsessiond`, `com.apple.mobileactivationd`, `com.apple.fseventsd`, `com.apple.mediaserverd` (`scripts/prepare-picasso-ram-data.py:40-47`). Script chỉ kiểm tra policy không được disable các job này; **không tự chứng minh** chúng đang chạy hay hoàn tất handshake.
- **FACT:** log v50 cho thấy launch thành công ở mức exec của `accountsd`, `akd`, `appleaccountd`, `CloudKeychainProxy`, `CircleJoinRequested`, `cloudpaird`, `calaccessd`, `iCloudNotification.framework/ind` (`build/v50-releaseproc/v50-ch40.log:2318-2342`, `2358-2368`).
- **FACT:** trong cùng log, AppleKeyStore shim phục vụ state query cho `DumpPanic`/`containermanager` với `state_context=0x0` hoặc absent; đây là bằng chứng shim tồn tại, không phải bằng chứng keybag/crypto hoàn chỉnh (`build/v50-releaseproc/v50-ch40.log:2329-2344`).
- **UNKNOWN:** `apsd` không xuất hiện trong các đoạn launch evidence đã khảo sát. “Không thấy trong sample” không chứng minh absent; nhưng hiện chưa có evidence tích cực là APNs connect thành công.
- **UNKNOWN:** có một mâu thuẫn bề mặt: `com.apple.mobile.lockdown` nằm trong disabled list nhưng v50 log vẫn thấy `lockdownd`. Có thể label launchd khác tên process, policy không áp vào job đó, hoặc process được start qua đường khác. Không nên suy ra lockdownd/pairing đã hoạt động đúng.
- **FACT:** `sheng-lite=1` không thấy trong boot args hiện tại; danh sách `lite_jobs` trong `BootWatchdogPolicy.c` có `com.apple.adid`, `com.apple.icloud.searchpartyd`, `com.apple.findmy.findmybeaconingd`, nhưng chỉ được disable khi tham số `sheng-lite` bật (`drivers/NativeMobileDisplay/boot-progress/BootWatchdogPolicy.c:17-31`, `94-103`). Trong `PE_builtin_boot_args`, entry `sheng-disable-jobs` hiện là `com.apple.cameracaptured` (`...:44`).

### Network baseline

- **FACT:** repo có evidence SSH/proxy/loopback hoạt động trong một số thí nghiệm, nhưng Safari/hostname test chưa kết luận được do thiếu instrumentation và UI library cũ (`docs/evidence/kd439-wifi-metal-20261125.md:180-189`). Điều này quan trọng vì mọi kết luận “server reject” đều vô nghĩa nếu DNS/TLS/TCP chưa ổn định.

---

## Kiến trúc đăng nhập Apple ID/iCloud trên iOS 16

### Các actor chính

| Actor | Vai trò kiến trúc | Mức tin cậy |
|---|---|---|
| Settings/Setup UI | Thu credential/2FA, hiển thị trạng thái account, bật/tắt service | FACT: vai trò UI hiển nhiên; chi tiết private |
| `Accounts.framework` + `accountsd` | Account database/gatekeeper cho iCloud/CalDAV/Exchange và service accounts | FACT: process path thấy trong picasso; vai trò tổng quát được tài liệu forensic/macOS mô tả [S13] |
| `appleaccountd` | Apple Account state/control plane; trên iOS 18 có entitlement AuthKit, APS-initiate, keybag user-session, CloudKit containers theo entitlement DB | FACT về entitlement iOS18 [S14]; UNKNOWN vai trò đầy đủ trên iOS16 |
| `akd` / AuthKit | Client xác thực Apple Account; nói GrandSlam/GSA, nhận/mint token cho service | FACT: process exists; nghiên cứu GSA chỉ rõ `akd` là nơi cần quan sát [S10][S11] |
| `adid` / ADI | Machine provisioning/anisette; tạo `X-Apple-I-MD*`/`X-Apple-AMD*` từ provisioning state | FACT từ phân tích Leith trên iOS16.7.11 [S8] |
| `mobileactivationd` | Activation/session info/activation state; giao tiếp activation flow qua `albert.apple.com` | FACT từ libimobiledevice + activation record analysis [S8][S12] |
| `securityd`, keychain, AppleKeyStore/keybag | Lưu credential/token, class keys, keychain sync local trust | FACT đối với kiến trúc chính thức [S2][S4]; picasso chỉ có state shim, không keybag operations |
| `CloudKeychainProxy`, `CircleJoinRequested`, `sosd`/Octagon/CDP | iCloud Keychain circle/join/recovery/escrow | FACT về tồn tại process/binary trên picasso; chi tiết Octagon private |
| `apsd` | Persistent APNs connection, connect/filter/presence/pubsub/keepalive | FACT từ nghiên cứu APNs iOS16.7.11 [S9] và WWDC CloudKit [S6] |
| `cloudd` | CloudKit transport/sync engine daemon | FACT từ WWDC/TN3163 [S6][S7] |
| `bird` | iCloud Drive/Documents sync/CloudDocs | FACT theo process/service documentation; exact internal private [S15] |
| `cloudphotod`/`cloudphotosd` | iCloud Photos sync | FACT tên daemon từ service inventories; UNKNOWN chi tiết iOS16 |
| `backupd`/SecureBackupDaemon/MobileBackup-adjacent jobs | iCloud/device backup flows | INFERENCE: tên/roles thay đổi theo platform; repo disable cả `backupd` và `nanobackupd` |
| `syncdefaultsd` | iCloud key-value/settings sync | FACT từ service inventories [S15] |
| `dasd` | Scheduler cho background sync/import/export | FACT từ WWDC/TN3163 [S6][S7] |
| `nsurlsessiond` | Background URL transfer cho nhiều service | FACT process/service tồn tại; mức phụ thuộc cụ thể của từng iCloud daemon là UNKNOWN |

### Luồng sign-in native ở mức kiến trúc

1. **Device activation trước account sign-in** — **FACT/INFERENCE.** Trên iPhone stock, activation tạo/lưu activation record với DeviceCertificate, UCRT, AccountToken, FairPlayKeyData và hardware identifiers. Nghiên cứu Leith trích activation record 8,125 byte: DeviceCertificate do “Apple iPhone Device CA” cấp, UCRT do `FDRDC-UCRT-SUBCA` cấp, AccountToken chứa serial/UDID/IMEI/MEID/IMSI/ICCID và activation ticket [S8].
2. **AuthKit/akd xác thực account** — **FACT.** GrandSlam Authentication dùng endpoint dạng `https://gsa.apple.com/grandslam/GsService2`; reverse engineering độc lập chỉ ra phải hook/quan sát `akd`, không chỉ Preferences hay web view [S10][S11].
3. **Anisette/device metadata đi kèm** — **FACT.** GrandSlam machine provisioning và các request GSA mang `X-Mme-Device-Id` (UDID), serial, client-info, signatures và BAA certificate; provisioning state do `adid` giữ trong `adi.pb`, bound to UDID [S8].
4. **2FA/trust decision là server-side** — **FACT.** Apple Platform Security mô tả Apple Account dùng password + 2FA, trusted devices/phone numbers, thông báo thay đổi account và các cơ chế chống brute-force/phishing; server quyết định khi nào yêu cầu mã và khi nào tin device [S1].
5. **Account/session được materialize cục bộ** — **INFERENCE.** Sau sign-in, `accountsd` duy trì account object/service switches, còn AuthKit/service tokens nằm trong keychain hoặc stores riêng; các daemon iCloud dùng token đó qua private framework. Chi tiết format token trên iOS16 là private/UNKNOWN.
6. **Service provisioning và sync** — **FACT/INFERENCE.** `cloudd` thực hiện CloudKit transport, `apsd` nhận push đánh thức sync, `dasd` lập lịch hoạt động nền; WWDC CloudKit mô tả chính xác chuỗi `apsd` nhận notification → app/framework import qua `cloudd`/`dasd` [S6][S7].
7. **Web-session path khác native-device path** — **FACT.** `pyicloud` cho thấy web automation có thể sign-in qua `idmsa.apple.com`, xử lý 2FA/trust và truy cập endpoints `setup.icloud.com`/webservice cho Drive/Contacts/Photos/Find My bằng session token/trust token [S16]. Điều này chứng minh không phải mọi dữ liệu iCloud đều bắt buộc native Apple silicon ở mọi đường truy cập. **INFERENCE:** nó không chứng minh native iOS daemon trên picasso có thể đi cùng đường đó hay server cho phép đăng ký device/keychain/push tương đương.

### Token/session và device identifiers ở mức khái niệm

- **FACT:** public implementations phân biệt web cookies/session/trust token và native AuthKit tokens; native flow còn có machine identifiers/anisette. Không nên đồng nhất “icloud.com login được” với “thiết bị đã đăng ký iCloud native”.
- **FACT:** Leith quan sát auth headers/tokens khác nhau cho Apple ID/GrandSlam, iCloud, App Store, Private Relay, iMessage/FaceTime; machine IDs anisette đi cùng hàng trăm/hàng nghìn request và không phải per-account provisioning [S8].
- **UNKNOWN:** exact lifetime, storage class, renewal policy của từng token trên iOS 16.7.16. Không nên xây kế hoạch dựa vào reverse-engineered token format trừ khi chỉ đọc trên thiết bị/test account của chính mình.

| Value | Origin/trust | Vai trò trong account/push/sync | Ý nghĩa cho picasso |
|---|---|---|---|
| UDID/serial/ECID/hardware IDs | Trên iPhone thật là hardware/factory identity; picasso chỉ có software seeds | Activation request, GrandSlam/anisette provisioning, nhiều request headers | Không thể tự coi seed là Apple silicon identity hợp lệ |
| DeviceCertificate/UCRT/AccountToken | Apple activation server cấp/lưu sau activation | Device registration substrate; một số certificate có thể tái dùng cho push/service authentication | Gate nền; thiếu activation record hợp lệ thì nhiều bước sau không có nghĩa |
| BAA certificate + service signing key | Key do device tạo/certify qua Humbug/BAA, certificate embed hardware identifiers | Server xác thực device-backed request cho một số service/provisioning | Không thể tái tạo bằng entitlement hay plist nếu không có attestation/private key hợp lệ |
| Anisette `X-Apple-I-MD*`/`X-Apple-AMD*` | `adid`/ADI derive từ provisioning state bound to UDID | Device metadata/anti-abuse trong GrandSlam và media services | Cần provisioning handshake hợp lệ; không phải random header |
| Push token/certificate | APNs Connect; certificate/device state được server chấp nhận | Persistent push channel, topic filter, presence/pubsub | Cần chứng minh ConnectResponse, không chỉ process `apsd` |
| Web session/trust token | `idmsa`/`setup.icloud.com` web flow sau password+2FA | Truy cập một số iCloud web services như pyicloud chứng minh | Cho thấy một phần data plane không đồng nhất với native registration, nhưng không thay native iOS daemon flow |
| Native service tokens | AuthKit/GrandSlam/service-specific, private formats | `accountsd`/service daemons dùng cho iCloud functions | Format/renewal/storage là private; chỉ nên quan sát hiệu ứng opaque |

---

## Nhóm service iCloud và ma trận khả thi

Định nghĩa gate server-side:

- **A — Account session:** cần account credentials/2FA/session token hợp lệ và entitlement account.
- **B — Device registration/push:** cần activation/device certificate/APNs token hoặc device record server chấp nhận.
- **C — Strong attestation/trust:** cần UCRT/BAA/ADI/FairPlay/secure hardware evidence, hoặc cryptographic circle/escrow trust mà thiết bị không thể tự ý gia nhập chỉ bằng cấu hình local.
- **E2E:** data category end-to-end encrypted theo Apple; thiếu keychain/key material sẽ chặn ngay cả khi network/account OK.

| Service / nhóm | Daemon/framework chính | Dependency chính | Server-side gate | Picasso feasibility hiện tại |
|---|---|---|---|---|
| Apple ID sign-in UI/session | Settings, `akd`/AuthKit, `accountsd`, `appleaccountd`, ADI/`adid` | network, local keychain, activation/anisette, 2FA | A; device proof thường đi kèm C; exact risk/server policy UNKNOWN | **Thấp–trung bình.** Daemons đã exec được nhưng chưa có activation/adi evidence; không giả định sign-in thành công |
| Account profile/CloudKit account metadata | `appleaccountd`, `accountsd`, `cloudd` | sign-in token, CloudKit container access | A, một số thao tác có thể B/C | **Trung bình sau sign-in**; chưa thể test trước account session |
| iCloud key-value/settings sync | `syncdefaultsd`, `cloudd`, `dasd`, `apsd` | account token + CloudKit; push để kịp thời | A; push là B nhưng không nhất thiết cho fetch thủ công | **Trung bình về mặt kiến trúc** nhưng hiện `syncdefaultsd` bị disable; candidate sớm sau sign-in |
| Contacts/Calendars/Reminders/Notes sync | `dataaccessd`, `calaccessd`, `remindd`, app-specific daemons, `cloudd`, `apsd` | account token + CloudKit/private database | A; một số data E2E tùy category/ADP | **Trung bình.** `calaccessd`/`remindd` exec evidence tốt; cần account/session |
| CloudKit third-party/CoreData sync | app/container, `cloudd`, `dasd`, `apsd` | account token + container entitlement; push cho remote changes | A + app/container authorization | **Trung bình** nếu sign-in OK; phù hợp làm sync tối thiểu vì có thể dùng test container |
| iCloud Drive/Documents | `bird`, CloudDocs/fileprovider components, `cloudd`, `nsurlsessiond`, `apsd` | account token, file metadata/assets, local storage | A; assets/storage quotas server-side | **Trung bình–thấp hiện tại** vì `bird` bị disable và storage/data protection chưa chuẩn |
| iCloud Photos | `cloudphotod`/`cloudphotosd`, `assetsd`, photoanalysis/mediaanalysis, `cloudd`, `nsurlsessiond`, `apsd` | account token, large object transfer, indexing, storage | A; quota/abuse controls server | **Thấp–trung bình.** Heavy dependency, dễ nhiễu bởi media/indexing/storage; không phải milestone đầu |
| iCloud Backup | `backupd`/backup infrastructure, keybag/data protection, `cloudd`/network | account token, device state, local keybag, storage quota | A + B/C nhiều khả năng; server kiểm tra device/account/quota | **Rất thấp hiện tại.** `backupd` disabled và explicit không claim keybag/password support |
| iCloud Keychain/passwords/passkeys | `securityd`, CloudKeychainProxy, circle/Octagon/CDP/SOS, keychain/keybag; Secure Enclave bảo vệ secret key trên iPhone thật | device trust, circle join/recovery, local keychain semantics, escrow/HSM | C/E2E; exact hardware-attestation requirement cho circle join là **UNKNOWN** | **Rất thấp.** Không nên dùng làm proof sớm vì local keybag/data protection và circle trust đều chưa chứng minh |
| Find My / device location | Find My daemons, `searchpartyd`, locationd, `apsd`, account/activation | sign-in + device registration + push + hardware/radio | B/C mạnh, Activation Lock server-side | **Rất thấp.** Out of scope sâu nhưng phụ thuộc activation và secure identity |
| Activation Lock | `mobileactivationd`, activation server, secure identity | activation record/UCRT/Find My state | C + server-side account/device binding | **Không nên kỳ vọng.** Không phải userland entitlement có thể bật |
| APNs transport | `apsd`, config bag `init.push.apple.com`, courier `*.push.apple.com` | TLS network, push cert/token, stable process lifecycle | B/C: server quyết định connect accept | **Blocker trung tâm.** `apsd` protected khỏi offline disable nhưng chưa có evidence ConnectResponse |
| Private Relay | `networkserviceproxy`, config/network, BAA certificates | device cert/anisette/account tier | C + subscription | **Ngoài phạm vi/thấp**; Leith cho thấy token flow dùng BAA hoặc anisette [S8] |

### Phân nhóm theo dependency

- **Có thể chỉ cần account session ở mức lý thuyết:** account metadata, một số CloudKit reads/writes, Contacts/Calendars/key-value, một phần Drive/Photos nếu server không yêu cầu device attestation riêng. **INFERENCE**: push chỉ ảnh hưởng freshness, không phải khả năng fetch ban đầu.
- **Cần push/device registration cho đúng nghĩa device experience:** APNs, remote-change wakeups, Find My, iCloud device presence, nhiều continuity flows.
- **Cần secure hardware/trust mạnh:** activation/UCRT/BAA-backed operations, anisette provisioning như Apple triển khai trên iPhone, Activation Lock, Private Relay device-authenticated tokens và một số E2E/keybag-dependent flows.
- **Cần circle/escrow trust riêng, chưa chắc là hardware attestation:** iCloud Keychain/recovery. Nó vẫn khó trên picasso vì thiếu keychain/keybag semantics chuẩn, nhưng không nên khẳng định server bắt buộc SEP/BAA cho mọi circle join khi tài liệu public không nói vậy.

---

## Trust boundary: cái gì patch được, cái gì không

### Client-side có thể thay đổi hợp pháp trong picasso

- **FACT:** có thể bật/tắt launchd jobs trong policy riêng của project, mount Data, thêm missing frameworks/daemons, thu log, sửa network/kernel drivers và điều khiển UI.
- **FACT:** entitlement nằm trong binary và launchd constraints có thể ảnh hưởng khả năng daemon khởi động/gọi Mach service. Trên picasso hiện đang chạy ở môi trường developer với nhiều kiểm soát đã nới.
- **INFERENCE:** patch client-side có giá trị để đạt các milestone *local*: daemon không crash, UI mở được, DNS/TLS connection được khởi tạo, XPC lookup không fail, account object được ghi vào DB.

### Server-side không thể thay bằng patch userland

- **FACT:** Apple server kiểm tra password/2FA/account state/risk; không có client patch nào biến credential sai thành đúng [S1].
- **FACT:** activation record là signed server artifact. Evidence công khai cho thấy activation flow/request chứa hardware identifiers và attestation/FairPlay material; exact field list của request iPhone8/iOS16 không được capture trực tiếp trong nghiên cứu đó, nên cần ghi nhận giới hạn version. Server vẫn là bên cấp và có thể kiểm chứng chuỗi này [S8][S12].
- **FACT:** BAA certificates embed hardware identifiers và được ký bởi Apple CA; signatures đi kèm request được tạo bằng key đã certified. Một client không có private key/attestation hợp lệ không thể tự tạo proof tương đương [S8].
- **FACT:** anisette provisioning là handshake server↔ADI/adid; provisioning state sau đó bound to UDID. Apple server không “gửi sẵn” machine identifier để copy; `adid` derive nó từ state được provision [S8].
- **FACT:** iCloud Keychain sử dụng circle của trusted devices và/hoặc escrow recovery với HSM/SRP; đây là bài toán trust giữa nhiều bên, không chỉ cấu hình local [S3][S4].
- **INFERENCE:** vì vậy “patch entitlement” không thể làm server cấp UCRT, chấp nhận BAA, tin anisette, cấp push token hay admit device vào keychain circle. Nó chỉ giúp client đi đến đúng điểm bị server chấp nhận/từ chối.
- **Ranh giới:** báo cáo này cố ý không đưa hướng dẫn giả mạo device identity, né 2FA, replay/proxy credential hay copy provisioning state từ thiết bị khác. Những hướng đó vừa không cần thiết cho milestone kỹ thuật hợp pháp, vừa có rủi ro pháp lý/account abuse.

---

## Failure modes và cách đọc log hợp pháp

### Bản đồ lỗi theo lớp

| Lớp | Triệu chứng điển hình | Cách phân biệt |
|---|---|---|
| Daemon chưa chạy/crash/disabled | UI spinner, XPC service lookup fail, “service not found”, process absent/respawn loop | So process list trước/sau; tìm launch/exec/panic/exit lines; trên stock dùng sysdiagnose/unified log |
| Framework/entitlement/config lỗi | daemon chạy nhưng không làm gì, sandbox denial, Mach lookup fail, missing container/account record | Log có subsystem của daemon, sandbox/AMS/launchd errors; kiểm tra plist và entitlement là thụ động/hợp pháp |
| Network/DNS/TLS | không có connection, timeout, TLS handshake fail, cert/time error | tcp-level endpoint reachability, DNS resolution, system time, CFNetwork errors. Không cần MITM để phân loại lớp này |
| Account auth fail | bad password, cần 2FA, account locked, trust required, token expired | AuthKit/akd error domain/status; UI yêu cầu 2FA; server response class. Chỉ test account của chính mình |
| Device provisioning/server reject | request đến server nhưng quay lại lỗi machine provisioning/anisette/activation/push connect | sau khi network chứng minh OK, lỗi lặp lại deterministic tại cùng phase; không cần giải mã secret |
| Push absent nhưng sync manual được | data có thể fetch khi mở app nhưng không tự cập nhật nền | `apsd` absent/Connect fail; CloudKit fetch manual vẫn tiến triển |
| Crypto/keybag/E2E fail | local keychain errors, “class key unavailable”, circle join fail, backup/keychain không enable | lỗi xảy ra trước hoặc độc lập network; liên quan `securityd`/keybag/SEP, không phải server reject đơn thuần |
| Server quota/service-specific reject | 4xx/5xx hoặc CloudKit/server error sau khi auth/token OK | tách theo service endpoint và correlation ID nếu log có; retry không đổi kết quả |

### Cách đọc log hợp pháp

- **FACT:** Apple khuyến nghị sysdiagnose và unified logging để phân tích CloudKit sync; WWDC/TN3163 nói rõ các process `apsd`, `dasd`, `cloudd` và vai trò của chúng trong import/export. CloudKit logging profile có thể bật thêm log cho mục đích debug hợp pháp [S6][S7].
- **FACT:** Apple cung cấp trang Profiles and Logs/sysdiagnose cho iOS/iPadOS [S17].
- **INFERENCE cho picasso:** vì rootfs không có đầy đủ công cụ stock, thứ tự thực dụng là: CDC markers (`PICASSO_EXEC`, `PICASSO_AKS`), process evidence qua SSH, timestamps, network reachability metadata, UI screenshots. Khi unified log/sysdiagnose chạy được thì mới dùng predicate theo process/subsystem.
- **Không cần và không nên mặc định:** bypass certificate pinning, MITM giải mã traffic, hook vào process để trích credential/token. Metadata TLS/DNS/TCP và server response class đủ để phân loại nhiều failure mode đầu tiên.

---

## Thứ tự chứng minh kết quả trên picasso

Thứ tự nên chứng minh, từ nền đến khó:

1. **Network foundation ổn định:** DNS, TCP 443/5223, TLS handshake metadata tới Apple endpoints; system time hợp lệ. Không chứng minh network xong thì mọi server-error hypothesis đều yếu.
2. **Daemon inventory:** exact launchd labels/paths/trạng thái của `mobileactivationd`, `apsd`, `akd`, `accountsd`, `appleaccountd`, `adid`, `securityd`, `cloudd`, `bird`, `syncdefaultsd`, `cloudphotod`, backup daemons. Phân biệt “binary exists”, “exec once”, “stay resident”, “Mach service registered”.
3. **Account UI non-destructive:** mở Settings Sign-in/Apple Account pane không panic/respring; chưa cần submit credential.
4. **Auth initiation:** dùng test account owned để xem flow có đến `akd`/GSA phase không. Nếu cần negative probe bằng password sai thì tối đa một lần để tránh rate-limit/risk scoring; mục tiêu là phân loại local-vs-network, không vượt xác thực.
5. **Successful account session:** với Apple Account test thuộc sở hữu người thí nghiệm, hoàn tất 2FA hợp pháp nếu server yêu cầu; kiểm chứng account xuất hiện và persist sau reboot.
6. **Token/service authorization opaque check:** chỉ chứng minh service hoạt động/không hoạt động, không trích xuất token.
7. **APNs evidence:** `apsd` chạy, fetch config bag, mở courier connection 5223/443, ConnectResponse success. Đây là một milestone độc lập rất quan trọng.
8. **Sync tối thiểu:** một object test trong CloudKit container hoặc Contact/Calendar test trên account test; xác nhận xuất hiện trên thiết bị thật khác/web của cùng chủ sở hữu.
9. **Drive small file**, sau đó mới **Photos small library**, rồi mới cân nhắc backup.
10. **Keychain/Find My/Activation Lock:** nhóm cuối, có khả năng không khả thi nếu thiếu activation/UCRT/keybag hoặc circle/device trust cần thiết.

### Blocker nhiều khả năng nhất

- **Activation/device certificate:** picasso không có Apple silicon identity thật; `unique-chip-id` chỉ là software seed. Nếu activation server không cấp activation record/DeviceCertificate/UCRT hợp lệ, nhiều nhóm B/C dừng ngay.
- **Keybag/data protection/secure key storage:** repo explicit “no keybag/key operations”; local secure token storage và E2E key handling không đạt semantics của iPhone thật. Điều này chắc chắn làm giảm/khó keychain và backup; mức ảnh hưởng chính xác đến AuthKit token storage là UNKNOWN.
- **ADI/anisette/FairPlay:** native GrandSlam provisioning trên iPhone thật đi qua ADI/adid và BAA-signed requests; picasso chưa có evidence provisioning state hợp lệ.
- **APNs:** nếu thiếu device certificate/push token, mọi service realtime đều xuống cấp; `apsd` chỉ chạy là chưa đủ.
- **General network/userland stability:** đây là blocker tầng dưới, dễ bị xem nhẹ vì daemon exec được.

---

## Checklist thí nghiệm an toàn theo độ khó

Nguyên tắc chung: chỉ dùng phần cứng/network/account thuộc sở hữu người thí nghiệm; account test riêng; không dùng credential thật của người khác; không trích token; không bypass server validation; mỗi bước phải có rollback là reboot image gốc hoặc đổi boot args/policy build mới.

| # | Độ khó | Thí nghiệm | Kết quả đạt | Nếu fail thì đọc gì |
|---|---|---|---|---|
| 1 | Rất dễ | Inventory read-only các plist/binary account stack và exact labels | Bảng label/path hiện hữu; xác nhận `apsd`/`akd`/`adid`/`cloudd` có mặt trong payload | payload extraction/audit, không cần boot |
| 2 | Dễ | Boot baseline và capture process list 5-10 phút | Phân biệt exec-once/resident/absent cho account stack | `PICASSO_EXEC`, process list, respawn count |
| 3 | Dễ | Kiểm tra DNS/TCP/TLS metadata tới `gsa.apple.com`, `idmsa.apple.com`, `init.push.apple.com`, một courier push | Chứng minh network foundation hoặc localize DNS/TCP/TLS | timestamp, DNS result, TCP/TLS error, system time |
| 4 | Dễ–trung | Mở Settings Apple ID sign-in pane, không nhập credential | UI render không crash; quan sát daemon nào start | UI screenshot, process delta, crash/panic log |
| 5 | Trung | Dùng account test, bắt đầu sign-in; nếu cần thì hủy trước khi submit thật | Xác định flow đến local validation/network/auth phase nào | akd/accountsd/appleaccountd evidence, CFNetwork class error |
| 6 | Trung | Hoàn tất sign-in/2FA hợp pháp trên account test | Account visible trong Settings và persist sau reboot | account UI state, process evidence, exact error screen |
| 7 | Trung | Kiểm tra server-side rejection tách bạch: lặp lại sign-in khi network đã OK | Nếu fail deterministic ở cùng auth/device phase, đánh dấu server/provisioning gate | timestamps + phase, không MITM, không né |
| 8 | Trung | Quan sát `apsd` và APNs control-plane metadata | Config bag/courier connect/ConnectResponse hoặc xác định exact fail point | apsd lifecycle, TLS endpoint, connect timing; không cần giải mã payload |
| 9 | Trung–khó | CloudKit/CoreData test container hoặc test contact/event roundtrip | Object tạo trên picasso xuất hiện trên second device/web cùng owner và ngược lại | cloudd/dasd/app logs, sync timestamps, server quota/error |
| 10 | Khó | Enable `syncdefaultsd` trong một image thí nghiệm riêng rồi test key-value/settings nhỏ | Chứng minh key-value sync tối thiểu | daemon lifecycle, account token use opaque, CloudKit errors |
| 11 | Khó | Enable `bird` trong image thí nghiệm riêng; sync một file text nhỏ qua iCloud Drive | File metadata/content roundtrip | bird/fileprovider/cloudd/nsurlsessiond errors |
| 12 | Khó | Photos test library rất nhỏ | Một ảnh roundtrip | cloudphoto/assets/media analysis/storage errors |
| 13 | Rất khó | Backup dry-run/enablement nếu UI cho phép | Chỉ ghi nhận có bắt đầu backup hay exact blocker; không cần hoàn tất | backup daemon/keybag/account/server errors |
| 14 | Rất khó / high risk | iCloud Keychain circle/join status | Chứng minh exact local/server/HSM trust blocker | securityd/CloudKeychainProxy/circle errors; không cố bypass |
| 15 | Không nên là giai đoạn đầu | Find My/Activation Lock behavior | Chỉ quan sát hợp pháp trên thiết bị/account của mình | activation/server state; không thao tác né khóa |

Các thí nghiệm 10-15 đòi hỏi thay launch policy/payload và do đó thuộc worker implementation khác; báo cáo này không tự sửa cấu hình.

---

## Nguồn và giá trị chứng minh

### Repo local

- `board.toml:9-17`, `161-213`, `288-331` — chứng minh target userland iOS16.7.16/iPhone10,3, offline-disabled jobs, unprotected developer data, `picasso-aks-state=1`.
- `scripts/prepare-picasso-ram-data.py:40-47`, `247-262` — chứng minh `apsd`, `nsurlsessiond`, `mobileactivationd` được bảo vệ khỏi offline disable, nhưng chỉ là policy constraint.
- `scripts/make-picasso-adt.py:125-136`, `176-214` — chứng minh software identity seeds và cách trình bày iPhone identity.
- `drivers/NativeMobileDisplay/boot-progress/BootWatchdogPolicy.c:17-31`, `44`, `94-103` — chứng minh `sheng-lite` có thể disable `adid`/Find My/searchparty nhưng hiện không bật trong boot args.
- `build/v50-releaseproc/v50-ch40.log:2318-2342`, `2358-2368` — evidence exec của `accountsd`, `akd`, `appleaccountd`, keychain/circle/iCloud-related processes.
- `docs/evidence/kd439-wifi-metal-20261125.md:180-189` — evidence network/UI còn giới hạn instrumentation.

### Apple official / developer

- **[S1] Apple Platform Security — Apple Account security**  
  https://support.apple.com/guide/security/apple-account-security-secbd5822138/web  
  Chứng minh password/2FA/trusted devices/account protection là security model chính thức; không phải chỉ client-side UI.
- **[S2] Apple Platform Security — iCloud security overview / iCloud encryption**  
  https://support.apple.com/guide/security/icloud-security-overview-secacde2d0da/web  
  Chứng minh iCloud sync/CloudKit/data categories và device-generated iCloud keys ở mức kiến trúc.
- **[S3] Apple Support — iCloud data security overview**  
  https://support.apple.com/en-us/102651  
  Chứng minh phân biệt standard data protection và Advanced Data Protection/E2E categories.
- **[S4] Apple Platform Security — Keychain data protection / secure keychain syncing / recovery / escrow**  
  https://support.apple.com/guide/security/keychain-data-protection-secb0694df1a/web  
  https://support.apple.com/guide/security/secure-keychain-syncing-sec0a319b35f/web  
  https://support.apple.com/guide/security/secure-icloud-keychain-recovery-secdeb202947/web  
  Chứng minh keychain securityd/SEP/data-protection và circle/escrow/HSM là trust boundary mạnh.
- **[S5] Apple Platform Security — Activation Lock security**  
  https://support.apple.com/guide/security/activation-lock-security-sec0f8dfd030/web  
  Chứng minh Activation Lock là server/device binding, không phải tính năng local bật tắt.
- **[S6] WWDC22 — Optimize your use of Core Data and CloudKit**  
  https://developer.apple.com/videos/play/wwdc2022/10119/  
  Chứng minh chuỗi `apsd` nhận push, `dasd` schedule, `cloudd` transport và quy trình sysdiagnose/logging.
- **[S7] Apple TN3163 — Understanding synchronization of NSPersistentCloudKitContainer**  
  https://developer.apple.com/documentation/technotes/tn3163-understanding-the-synchronization-of-nspersistentcloudkitcontainer  
  Chứng minh chi tiết nhiều system service tham gia sync và sysdiagnose là cách hợp pháp đọc hoạt động.
- **[S17] Apple Developer — Profiles and Logs / sysdiagnose**  
  https://developer.apple.com/feedback-assistant/profiles-and-logs/?name=sysdiagnose  
  Chứng minh kênh chính thức để thu diagnostic profiles/logs.
- **[S18] Apple Platform Deployment — network requirements / APNs ports**  
  https://support.apple.com/guide/deployment/configure-devices-to-work-with-apns-dep2de55389a/web  
  Chứng minh APNs dùng TCP 5223 primary/443 fallback và yêu cầu network đặc biệt; chi tiết exact page có thể thay đổi theo revision.

### Public reverse-engineering / measurement

- **[S8] D.J. Leith — Device And User Identifiers In iPhone Network Traffic: Activation, Attestation And Anisette**  
  https://www.scss.tcd.ie/doug.leith/pubs/iphone_identifiers.pdf  
  Nguồn mạnh nhất cho activation record fields, UCRT/BAA, anisette provisioning qua GrandSlam, `adid`/`adi.pb`, binding to UDID, APNs/push cert identifiers. Measurement trên iPhone8/iOS16.7.11; rất gần target iOS16.7.16 nhưng không phải cùng model/build chính xác.
- **[S9] D.J. Leith — Intercepting And Decoding Apple Push Notification Traffic From An iPhone**  
  https://www.scss.tcd.ie/doug.leith/pubs/apns_report.pdf  
  Chứng minh `apsd` fetch config bag `init.push.apple.com`, courier hosts, port 5223/443, TLS1.3/ALPN, Connect message fields: token/state/flags/interface/software/hardware/certificate/nonce/signature/protocol version, topic filters, keepalive/presence/pubsub.
- **[S10] vtky — Apple ID auth (part 1/2)**  
  https://vtky.github.io/2020/05/19/appleid-auth-part-1  
  Chứng minh GSA/SRP/GrandSlam và tầm quan trọng của `akd`; là writeup reverse engineering, không phải spec Apple.
- **[S11] MathewYaldo/Apple-GSA-Protocol**  
  https://github.com/MathewYaldo/Apple-GSA-Protocol  
  Nguồn community về AuthKit/GSA endpoint và `akd`; dùng để corroborate, không dùng làm hướng dẫn vận hành.
- **[S12] libimobiledevice/libideviceactivation**  
  https://github.com/libimobiledevice/libideviceactivation/  
  Chứng minh public implementation của activation/deactivation và endpoints `drmHandshake`/`deviceActivation`/`albert.apple.com`; hữu ích để hiểu phase activation hợp pháp.
- **[S16] pyicloud**  
  https://github.com/picklepete/pyicloud  
  Chứng minh web-session path `idmsa.apple.com`/`setup.icloud.com`/webservice endpoints và 2FA/trust flow. Không chứng minh native device registration.
- **[S13] iOS digital forensic handbook — Apple Account artifacts**  
  https://urock-ailab.github.io/forensics-handbook/ios/02-artifacts/system-account/apple-account.html  
  Chứng minh account database `Accounts3.sqlite` và sự phân tán của trạng thái account qua nhiều preference/artifact; nguồn forensic/community, cần đối chiếu binary thật.
- **[S14] J’s Entitlement Database — `appleaccountd`**  
  https://newosxbook.com/ent.php?exec=appleaccountd&osVer=iOS18  
  Chứng minh entitlement iOS18 của `appleaccountd` như AuthKit private client, APS connection initiate, keybag user-session và CloudKit container identifiers; không chứng minh vai trò đầy đủ trên iOS16.
- **[S15] The Apple Wiki / simulator service inventories**  
  https://theapplewiki.com/wiki/Services  
  Chứng minh tên service/daemon phổ biến như `bird`, `cloudd`, `cloudphotod`, `syncdefaultsd`; nguồn community/inventory, dùng để định danh chứ không đủ để kết luận protocol.
- **[S19] Hackintosh prior art — Dortania Fixing iServices**  
  https://dortania.github.io/OpenCore-Post-Install/universal/iservices.html  
  Chứng minh trên macOS/Hackintosh server validation phụ thuộc serial/MLB/ROM/SystemUUID và account reputation. **Không suy trực tiếp sang iOS** vì iOS có SEP/UCRT/BAA/activation mạnh hơn; chỉ là prior art về server-side risk/device validity.

### Open-source Darwin

- **Apple OSS distributions Security**  
  https://github.com/apple-oss-distributions/Security  
  Có giá trị cho một số thành phần Security/keychain historically open, nhưng AuthKit, Accounts daemon, CloudKit daemon, apsd, ADI/FairPlay và server-side logic không phải open-source đầy đủ. **INFERENCE:** open-source Darwin không đủ để reconstruct end-to-end sign-in.

---

## Câu hỏi còn mở và kết luận thực dụng

### Câu hỏi còn mở

1. `apsd` trong payload hiện tại có thật sự start/stay resident không? Nếu có, nó đến được phase config bag/courier/ConnectResponse nào?
2. `mobileactivationd` trên picasso hiện tạo activation session/info local được không, hay fail ngay vì thiếu FairPlay/SEP/activation state? Cần runtime evidence hợp pháp, không giả định.
3. `adid` hiện có chạy không khi `sheng-lite` tắt, và nếu chạy thì fail ở FairPlay/UDID/provisioning state nào?
4. Native Apple Account sign-in trên iOS16 có bắt buộc BAA/anisette ở mọi tài khoản/risk tier, hay chỉ một số flow? Public evidence cho thấy nó được dùng mạnh, nhưng exact server policy là UNKNOWN.
5. Service sync nào trên picasso có thể chạy với account session mà không cần push/strong attestation? Câu trả lời thực tế chỉ có bằng thí nghiệm sau khi sign-in.
6. Mức thiếu keybag/SEP ảnh hưởng token storage thông thường đến đâu: chỉ giảm security semantics, hay khiến AuthKit/account daemon fail hoàn toàn?

### Kết luận thực dụng

Picasso không nên đặt mục tiêu “bật iCloud” như một boolean duy nhất. Mục tiêu hợp lý là một **thang kết quả**: daemon inventory → account UI → auth initiation → account session persist → APNs ConnectResponse → một CloudKit/sync roundtrip tối thiểu → Drive/Photos → các service hardware-trust. Theo evidence hiện có, các bước đầu đã có nền tảng process đáng khích lệ, nhưng những gate quyết định nằm ở activation/device certificate/anisette/keybag và server-side validation. Do đó thành công nhiều nhất trong ngắn hạn nên được định nghĩa là **chứng minh chính xác phase nào hoạt động và phase nào bị server/local trust chặn**, không phải né các gate đó. Nếu một sync roundtrip tối thiểu xảy ra, đó là kết quả rất có giá trị; nếu không, failure matrix trên vẫn cho phép xác định blocker một cách hợp pháp và tái lặp.
