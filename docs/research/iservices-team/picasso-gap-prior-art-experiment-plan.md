# Picasso iServices: gap analysis, prior art và kế hoạch thí nghiệm an toàn

Ngày: 2026-11-27  
Phạm vi: Apple ID/iCloud/iMessage/FaceTime/App Store trên port `UniXNU-picasso-kd439` (iOS 16.7.16 userland, Xiaomi Redmi K30 5G/`picasso`, SM7250).  
Ranh giới: báo cáo chỉ đọc repo và nguồn public; không boot/fastboot/thiết bị, không sửa kernel/driver/payload, không hướng dẫn vượt xác thực Apple/2FA, né server validation/DRM/activation lock, lấy credential, hoặc giả mạo serial/UDID/attestation.

## Mục lục

1. [Kết luận điều hành](#1-kết-luận-điều-hành)
2. [Cách đọc FACT / INFERENCE / UNKNOWN](#2-cách-đọc-fact--inference--unknown)
3. [Trạng thái picasso hiện tại](#3-trạng-thái-picasso-hiện-tại)
4. [Inventory component × hiện trạng × vai trò × bằng chứng × inspection tiếp theo](#4-inventory-component--hiện-trạng--vai-trò--bằng-chứng--inspection-tiếp-theo)
5. [Gap analysis theo thứ tự blocker](#5-gap-analysis-theo-thứ-tự-blocker)
6. [Prior art và transferability](#6-prior-art-và-transferability)
7. [Pháp lý, trust boundary và rủi ro](#7-pháp-lý-trust-boundary-và-rủi-ro)
8. [Lộ trình thí nghiệm an toàn cho picasso](#8-lộ-trình-thí-nghiệm-an-toàn-cho-picasso)
9. [Việc cụ thể nên làm trong repo sau này](#9-việc-cụ-thể-nên-làm-trong-repo-sau-này)
10. [Nguồn public và repo evidence](#10-nguồn-public-và-repo-evidence)
11. [Câu hỏi còn mở](#11-câu-hỏi-còn-mở)

## 1. Kết luận điều hành

1. **FACT — nhiều daemon iServices lõi đã thực sự exec trên picasso**, ít nhất trong các log gần đây: `keybagd`, `fairplayd.H2`, `amsaccountsd`, `identityservicesd`, `imagent`, `lockdownd`, `accountsd`, `akd`; `apsd` cũng xuất hiện như một thread/process trong một log Wi-Fi. Điều này phủ nhận giả thuyết “thiếu toàn bộ userland iServices”. Tuy nhiên exec không đồng nghĩa daemon sống lâu, hoàn tất registration hay có network/session.
2. **FACT — root userland là iPhone10,3 iOS 16.7.16/20H392 được pin hash và không bị viết lại trong repo**, còn kernel backend là Darwin 23/21H461 lấy từ iPadOS 17.7.11. Đây là một nền rất mạnh để có mặt file stock, nhưng cũng là một ABI/version skew đáng nghi cho các service nhạy cảm.
3. **FACT — AppleKeyStore hiện chỉ là adapter trả state ở môi trường unprotected**: nó từ chối keybag handle/persona/key operations và tài liệu repo nói rõ “does not claim to implement secure storage or a working keychain”. Đây là blocker nội tại lớn nhất cho keychain, token/session bền vững và nhiều luồng iServices.
4. **INFERENCE — blocker lớn tiếp theo không phải “thiếu binary” mà là identity/activation/trust**: picasso dùng `iPhone10,3`/D22 để chọn userland/artwork nhưng tài liệu generator nói rõ không claim Apple device identity; `unique-chip-id` chỉ là software seed cho `IOPlatformUUID`, không phải Apple silicon/ECID thật, không có SEP và không có activation record hợp lệ đã chứng minh.
5. **UNKNOWN — Apple server sẽ chấp nhận/từ chối ở mức nào**: không có public evidence đủ mạnh để kết luận iCloud/App Store/iMessage có thể đăng nhập hay activation trên môi trường này. Phải đo theo từng bậc, dùng tài khoản thử nghiệm của chính người dùng, không giả mạo identity.
6. **INFERENCE — lộ trình thực dụng là inventory → observability → sign-in UI/session → push/IDS/App Store observation**. Chạy thẳng vào iMessage/App Store sẽ không phân biệt được lỗi daemon local, keychain, activation, network hay server reject.

## 2. Cách đọc FACT / INFERENCE / UNKNOWN

- **FACT**: có bằng chứng trực tiếp trong repo/log/artifact được trích dẫn. Với artifact nhị phân, FACT giới hạn ở điều đã parse/quan sát được, không suy rộng.
- **INFERENCE**: suy luận hợp lý từ FACT (ví dụ: stock IPSW unchanged ⇒ file stock rất có khả năng hiện diện), nhưng chưa có readback từng file trên booted system.
- **UNKNOWN**: chưa đủ bằng chứng. UNKNOWN không có nghĩa là không thể; nó chỉ nghĩa là cần inspection/experiment.

Các nhãn hiện trạng trong bảng:

- **YES-RT**: đã thấy exec/process trong log trên picasso.
- **YES-INF**: chưa thấy runtime nhưng rất có khả năng là file stock của userland 20H392 unchanged.
- **PARTIAL**: có một phần chức năng hoặc có process nhưng thiếu backend/trust cần thiết.
- **DISABLED**: có trong chính sách disable của repo.
- **UNKNOWN**: không xác định được từ repo/log hiện có.

## 3. Trạng thái picasso hiện tại

### 3.1 Userland, kernel và trustcache

| Chủ đề | Bằng chứng repo | Ý nghĩa cho iServices |
|---|---|---|
| Userland | **FACT**: `board.toml:9-18` pin `iPhone10,3`, iOS `16.7.16`, build `20H392`, device class `d22ap`; `scripts/picasso_target.py:28-53` pin hash OS/SystemOS/root windows và `LAUNCHD_SHA256`. | Đây là userland iPhone X stock. Nhiều binary/daemon iServices nên có mặt như trên thiết bị thật, nhưng repo không chứa rootfs 8 GiB để inventory offline đầy đủ. |
| Kernel backend | **FACT**: `scripts/picasso_target.py:17-24` nói port tiếp tục build XNU 10063 với backend/kext 21H461 (iPadOS 17.7.11) thay vì kernel retail iPhone. | **INFERENCE**: ABI mismatch userland iOS16 ↔ kernel/kext Darwin23 đã từng gây lỗi IOSurface; các contract liên quan security/network/userclient của iServices chưa được qualify. |
| Trustcache | **FACT**: `board.toml:319-322` pin bundle `eb1475f6…`; parse in-memory `build/w22-final/payload.img` cho thấy bundle gồm 3 module: module0 v2 2760 entries sha256 `b7ab28e0…` (OS static), module1 61 entries sha256 `8aae4c42…` (SystemOS), module2 owner 78 entries sha256 `5bc705d9…`; toàn bundle sha256 `317a2d89…`, length 69664. | Trustcache Apple stock rất có khả năng đã cover các daemon stock. Module owner chỉ cần cho SSH/WebKit/GPU/addons, không phải bằng chứng thêm iServices. Cần map CDHash→path để chứng minh từng binary cụ thể. |
| Payload | **FACT**: `build/w22-final/payload.img` chứa `kernel.macho`, `kernel.macho.trustcache`, `scratch-data.img`, `kernel.macho.adt`, `kernel.macho.gpuaddon`, `unixnu.toml`; gpuaddon có 931 entries, gồm SSH/Unix tools, dropbear, Safari/WebKit cryptex và NativeAdrenoMetal markers. | Payload không phải rootfs đầy đủ; nó bổ sung công cụ quan sát và addon. Các daemon iServices lõi phải đến từ OS/SystemOS stock trên UFS root, không phải addon. |
| AMFI/launch constraints | **FACT**: `HANDOFF-DEVIN.md:24-26` ghi root SSH từng hoạt động và `sheng-no-lc=1` giúp Safari cryptex không vi phạm Launch Constraint; payload args hiện có `amfi_allow_any_signature=1`, `sheng-no-lc=1`. | Cần thiết cho bring-up nhưng là môi trường developer/non-production. Kết quả iServices đo trong chế độ này không nên diễn giải như chứng minh tương thích production. |

### 3.2 Data, launch policy và runtime jobs

| Chủ đề | Bằng chứng repo | Ý nghĩa |
|---|---|---|
| Data | **FACT**: `board.toml:327-331` dùng packed persistent unencrypted developer Data; `docs/persistent-data-20g.md:3-5` nói storage unencrypted, không implement keybags/passcode/secure erasure. | Account token/keychain nếu ghi xuống Data không có data-protection thật. Không nên dùng tài khoản cá nhân chính. |
| Offline disabled jobs | **FACT**: `board.toml:161-219` disable nhiều job, trong đó liên quan iServices: `com.apple.bird`, `com.apple.mobile.keybagd`, `com.apple.mobile.lockdown`, `com.apple.mobileassetd`, `com.apple.mobile.softwareupdated`, `com.apple.softwareupdateservicesd`, `com.apple.syncdefaultsd`, CommCenter/camera/location/NFC… Scratch data trong `build/w22-final/payload.img` cũng chứa đúng XML `disabled.plist` này. | Một số service sync/pairing/update bị tắt cố ý để boot ổn định. Đây là gap cấu hình, nhưng không nên bật hàng loạt vì các job này ban đầu bị tắt để tránh watchdog/dependencies. |
| Protected jobs | **FACT**: `scripts/prepare-picasso-ram-data.py:37-47` cấm disable `com.apple.apsd`, `com.apple.nsurlsessiond`, `com.apple.mobileactivationd` cùng các job boot/UI. | Ý đồ repo là giữ push/activation/network session ở trạng thái khả dụng. Đây là dấu hiệu tốt nhưng chưa chứng minh chúng chạy đúng. |
| Runtime enable patch | **FACT**: `board.toml:155-160` chỉ runtime-enable `bluetoothd` và `wifid`; `patches/picasso-runtime-jobs-xnu.patch:136-146,260-286` viết lại `disabled.plist` trước launchd chỉ cho hai key đó và in `PICASSO_JOBS`. | Cơ chế runtime jobs tồn tại, nhưng chưa tổng quát cho iServices. Không nên thêm iServices vào đây mù; cần xác định exec/exit/network trước. |
| Identity/ADT | **FACT**: `scripts/make-picasso-adt.py:14-17` nói không claim Apple device identity; `:129-131` gọi `unique-chip-id` là software identity seed, không phải Apple silicon ID; `:192-209` thêm security status dev-fused; `:226` giữ `amfi-only-platform-code`; ADT hiện có model `iPhone10,3`, target `D22`, product-id artwork. | Đây là “đủ giống” để userland iPhone X chạy UI, nhưng không phải identity hardware Apple thật. Server-side activation/attestation là vùng UNKNOWN/hard risk. |

### 3.3 Runtime evidence quan trọng

Các log hiện có là Wi-Fi/audio experiments nhưng cùng release userland, nên rất hữu ích cho inventory. `PICASSO_EXEC ok` chứng minh kernel đã exec path tương ứng; không chứng minh daemon còn sống hay thành công.

| Evidence | Ví dụ trích dẫn |
|---|---|
| `keybagd` exec | `build/v48-releaseproc/v48.log:1932` `PICASSO_EXEC ok pid=12 path=/usr/libexec/keybagd` |
| `fairplayd.H2` exec | `build/v48-releaseproc/v48.log:2232` |
| `amsaccountsd` exec | `build/v48-releaseproc/v48.log:2269` |
| `identityservicesd` exec | `build/v48-releaseproc/v48.log:2290` |
| `imagent` exec | `build/v48-releaseproc/v48.log:2293` |
| `lockdownd` exec | `build/v48-releaseproc/v48.log:2289` |
| `accountsd` exec | `build/v48-releaseproc/v48.log:2373` |
| `akd` exec | `build/v48-releaseproc/v48.log:2351` |
| `securityd` AKS activity | `build/v48-releaseproc/v48.log:2434-2442` và các selector sau đó |
| `apsd` process/thread seen | `build/v43-releaseproc/v46.log:18448` và `:22273` (`name=apsd`) |
| `mobileactivationd` absent in sampled logs | Không thấy `PICASSO_EXEC`/process line trong các log đã grep; vẫn là protected job theo policy. |

**FACT quan trọng nhất:** `accountsd`, `akd`, `amsaccountsd`, `identityservicesd`, `imagent`, `securityd`, `keybagd`, `lockdownd` không chỉ là file suy đoán — chúng đã xuất hiện trong execution trace. **UNKNOWN:** các process này có sống sót, hoàn thành bootstrap, mở được XPC endpoint, hay fail sau đó không.

## 4. Inventory component × hiện trạng × vai trò × bằng chứng × inspection tiếp theo

| Component | Present in repo/runtime? | Required for | Evidence hiện có | Next inspection trên booted system |
|---|---|---|---|---|
| `launchd`, `xpcproxy`, XPC/bootstrap | YES-RT | nền mọi daemon/service | `PICASSO_EXEC ok pid=1 path=/sbin/launchd`; nhiều xpcproxy trong log | `ps` snapshot theo thời gian; exit reason; xpc endpoint registration |
| `configd`, `notifyd`, `cfprefsd`, `logd`, `runningboardd`, `backboardd`, SpringBoard | YES-RT/PARTIAL | service infra, UI, preferences/log | Protected jobs; logs có SpringBoard/backboardd/configd | xác nhận log stream available hay chỉ CDC/kernel probes |
| `Accounts.framework/accountsd` | YES-RT | account database, Apple ID sign-in state | `v48.log:2373` exec | process lifetime, XPC service `com.apple.accountsd.accountmanager`, databases/preferences được tạo chưa |
| `AuthKit.framework/akd` | YES-RT | Apple ID auth flows/token exchange | `v48.log:2351` exec | lifetime, outgoing TLS attempts, error strings trong unified logs nếu có |
| `AppleMediaServices.framework/amsaccountsd` | YES-RT | media/App Store account session | `v48.log:2269` exec | lifetime, XPC endpoint, account state khi mở App Store |
| `securityd` | YES-RT/PARTIAL | keychain, cert trust, token storage | AKS selectors trong `v48.log:2434+` | exit/liveness; keychain files; selector failure map; unified log |
| `keybagd` + AppleKeyStore/MobileKeyBag | PARTIAL | data protection/keychain/session keys | `keybagd` exec; adapter chỉ state queries (`docs/keystore-state-investigation.md:74-80`) | xác định selector nào fail, liệu keychain write/read có hoạt động không |
| `apsd` | YES-RT(weak)/PARTIAL | Apple Push Service connectivity, iMessage/MDM/push wake | protected job; `apsd` thread/process lines in `v46.log:18448,22273` | confirm process persistent, network connection 443/5223 nếu áp dụng, push registration logs |
| `IDS.framework/identityservicesd` | YES-RT | IDS device/account registration, iMessage/FaceTime activation | `v48.log:2290` exec | process lifetime, IDS queries/registration errors, endpoint visibility |
| `IMCore.framework/imagent` | YES-RT | iMessage account agent/local messaging plumbing | `v48.log:2293` exec | activation state machine, relation to IDS/APS/account |
| `lockdownd` | YES-RT but policy-confusing | pairing, device service state, activation-adjacent local state | `v48.log:2289` despite `com.apple.mobile.lockdown` in offline disabled list | determine why exec occurred: different label, early boot path, xpcproxy, or disabled policy mismatch; inspect plist label |
| `mobileactivationd` | UNKNOWN binary/POLICY-protected, no runtime evidence | factory/device activation state, activation server interaction | protected in `prepare-picasso-ram-data.py:45-47`; absent in sampled logs | inspect exact plist/path and force no modifications; observe only via legitimate Settings/sign-in flow |
| `fairplayd.H2` | YES-RT | FairPlay/DRM license handling | `v48.log:2232` exec | only observe; do not instrument or bypass DRM internals |
| `installd` | UNKNOWN | app install/update, App Store download completion | no runtime evidence in sampled logs; `lsd`/container infra visible | open App Store/free download and trace exec/exit/container errors |
| `itunesstored` / `appstored` / store download/account daemons | UNKNOWN | storefront, purchase/download workflow | no runtime evidence in sampled logs; exact iOS16 process split needs rootfs plist inventory | inventory `/System/Library/LaunchDaemons`, `/System/Library/PrivateFrameworks/*Commerce*`, AppleMediaServices paths |
| `cloudd` | UNKNOWN | iCloud account/cloud services coordination | no runtime evidence in sampled logs | inventory and observe after Apple ID sign-in UI |
| `bird` | DISABLED | iCloud Drive/CloudKit file syncing | in `offline_disabled_jobs` (`board.toml:180`) | do not enable initially; only after sign-in baseline and crash analysis |
| `syncdefaultsd` | DISABLED | settings/preferences sync | `board.toml:206` | enable only in isolated experiment after keychain/network evidence |
| `mobileassetd` | DISABLED | assets sometimes needed by UI/services | `board.toml:196` | determine whether sign-in/App Store errors mention asset downloads before considering |
| `softwareupdated`/`softwareupdateservicesd` | DISABLED | OS update, not core sign-in | `board.toml:193,205` | leave disabled; irrelevant to first iServices proof |
| `webpushd`/Safari WebKit cryptex | YES in payload addon, PARTIAL runtime | Safari/Web Push experiments; not proof of system APNs | addon inventory; HANDOFF says Safari cryptex daemons no LC violations | use only as a network/auth UI probe; do not treat webpush as iOS app push |
| CommCenter/baseband/SMS carrier path | DISABLED/UNIMPLEMENTED | phone-number activation, cellular SMS/calls | CommCenter disabled in `board.toml:167-169`; radio not implemented | out of scope initially; email-handle iMessage is more plausible than phone-number activation |
| Networking (`wifid`, `configd`, `nsurlsessiond`) | PARTIAL | all Apple server traffic | `wifid` runtime enabled; SSH historically works; Wi-Fi currently experimental | first establish stable UI network + DNS/TLS without debugging Wi-Fi in this task |

## 5. Gap analysis theo thứ tự blocker

### G0 — Repo không chứa rootfs đầy đủ để inventory offline (FACT)

Không có file >500 MiB/rootfs 8 GiB trong workspace; root OS/SystemOS nằm trong layout UFS/root image và tài liệu nói chúng được pin hash. Vì vậy bảng inventory không thể kết luận byte-level cho mọi path. **Cách xử lý đúng:** inventory read-only trên booted system qua SSH/dropbear, hoặc extract rootfs từ chính input IPSW trong một task riêng; không dùng payload addon làm thay rootfs.

### G1 — Keychain/Data protection/AppleKeyStore chưa phải implementation thật (FACT)

`docs/keystore-state-investigation.md:74-80` mô tả adapter chỉ trả session/device-state cho context 0, từ chối keybag handle và mọi key operation. `docs/persistent-data-20g.md:3-5` xác nhận Data unencrypted và không có keybags/passcode/secure erasure. Đây là blocker cho:

- lưu token/session Apple ID an toàn;
- keychain sync và các dịch vụ phụ thuộc keychain;
- activation/IDS nếu chúng yêu cầu keypair được bảo vệ hoặc attestation;
- tin cậy của bất kỳ “signed-in” nào sau reboot.

**INFERENCE:** có thể vẫn mở UI và nhận một số lỗi auth/network trước khi keychain là blocker, nhưng không nên kỳ vọng iCloud/iMessage/App Store hoàn chỉnh khi key operations bị reject.

### G2 — Device activation/identity/attestation chưa được thiết lập (FACT + UNKNOWN)

ADT cung cấp model/target/product artwork và software identity seed, nhưng generator tự nói không claim Apple device identity. Không có Secure Enclave Apple, BootROM chain, effaceable storage, hay activation record đã được chứng minh. Do đó:

- **UNKNOWN**: `mobileactivationd` có chạy và/hoặc activation server có chấp nhận thiết bị hay không.
- **UNKNOWN**: server iServices có yêu cầu attestation mạnh cho từng service hay chỉ yêu cầu account/session/device hợp lệ ở mức mềm.
- **INFERENCE**: nếu server reject, patch userland không thể hợp pháp “sửa” điều đó; không được giả mạo serial/UDID/attestation.

### G3 — Launch policy hiện tại là boot-bringup policy, không phải iServices policy (FACT)

Offline policy tắt nhiều daemon để tránh watchdog/crash trên phần cứng chưa đủ. Một số job bị tắt trùng với dependency iServices (`bird`, `syncdefaultsd`, `mobileassetd`, `mobile.lockdown`). Tuy nhiên log lại thấy `lockdownd`/`keybagd` exec, nên label và runtime path chưa được hiểu đúng. **Không nên** xoá hết khỏi `offline_disabled_jobs`; cần inventory plist label và process lifecycle trước.

### G4 — Version/ABI skew iOS16 userland ↔ Darwin23/iPadOS17 backend (FACT/INFERENCE)

Repo đã ghi runtime validation pending cho iOS16 userland với backend 21H461 (`scripts/picasso_target.py:60-65`). IOSurface đã có lỗi ABI thực tế. **INFERENCE:** security/keystore/network/IOKit user-client contract của iServices cũng có thể mismatch, và lỗi có thể xuất hiện trước cả server boundary.

### G5 — Network/baseband còn non-production (FACT/INFERENCE)

iServices cần HTTPS/TLS ổn định. Wi-Fi/SSH từng hoạt động nhưng vẫn đang trong chuỗi thí nghiệm; CommCenter/baseband bị tắt/chưa implement. **INFERENCE:** email-based Apple ID sign-in/App Store là mục tiêu khả thi hơn phone-number/SMS activation. Mọi thí nghiệm server phải đợi network baseline đủ ổn định; báo cáo này không debug Wi-Fi.

### G6 — Observability chưa đủ để phân biệt lỗi local vs server (FACT)

`PICASSO_EXEC` đang bị flood bởi `xpcproxy` và cap số mẫu; ta thấy exec nhưng không biết process lifetime. AKS có selector logging nhưng chưa map đầy đủ semantic/exit. Unified logs/userspace log chưa được khai thác. Không có instrumentation này, một lỗi sign-in không thể phân loại đúng.

## 6. Prior art và transferability

| Prior art | Nó chứng minh gì | Khác biệt macOS/x86 vs iOS ARM64 | Transferable cho picasso | Không transferable / cảnh báo | Nguồn |
|---|---|---|---|---|---|
| Hackintosh/OpenCore iServices | iServices có yếu tố server-side rất mạnh; account history và identity presentation ảnh hưởng đăng nhập iMessage/FaceTime/iCloud; cộng đồng theo dõi MLB/ROM/SystemProductName/SystemSerialNumber/SystemUUID. | macOS x86 dùng SMBIOS/NVRAM và không có iOS factory activation/SEP flow giống iPhone. | **Medium**: bài học khung — server trust không patch được bằng daemon local; cần tách local config và server reject. | **Không dùng làm recipe**: guide thảo luận generated serial/MLB; báo cáo này không khuyến nghị hay hướng dẫn giả mạo identity. | Dortania iServices: https://dortania.github.io/OpenCore-Post-Install/universal/iservices.html |
| qemu-t8030 | QEMU mô phỏng iPhone 11/T8030, boot kernel/userspace/launchd/console shell, có iOS14/15 milestones; restore vẫn incomplete. | Đây là emulation Apple silicon-like, không phải phần cứng Qualcomm thật; vẫn phải model NVRAM/SEP/storage. | **Medium**: cho thấy boot/userspace là một bài toán khác với service trust; cần instrument từng subsystem. | Không chứng minh iServices/Apple ID hoạt động; restore/activation incomplete. | https://github.com/TrungNguyen1909/qemu-t8030 và wiki Project status |
| ChefKiss Inferno/QEMUAppleSilicon | Fork QEMU hỗ trợ Apple ARM guests, command-line có `sep-rom`, `sep_nvram`, `effaceable`, nvram, root/firmware/syscfg. | Cũng nhắm Apple ARM device model, không phải Qualcomm XNU port; nhưng hiện đại hơn qemu-t8030. | **Medium-high cho architecture**: xác nhận SEP/NVRAM/effaceable là các cấu phần riêng, không thể xem nhẹ. | Không phải evidence rằng server activation hay iServices hợp pháp hoạt động. | https://github.com/ChefKissInc/QEMUAppleSilicon/ ; https://chefkiss.dev/guides/inferno/running-restoring/ |
| Corellium | Virtual iPhones có giá trị security research; vụ kiện Apple/Corellium kết thúc settlement sau các phán quyết fair-use trong phạm vi tranh tụng cụ thể. | Corellium là nền virtualization thương mại trên môi trường do họ kiểm soát; không phải recipe cho phần cứng không phải Apple. | **Low-medium**: chứng minh iOS có thể chạy ngoài thiết bị retail trong ngữ cảnh nghiên cứu chuyên sâu. | Không suy ra quyền chạy iServices trên picasso, không phải legal clearance phổ quát; settlement confidential và jurisdiction-specific. | Register 2023: https://www.theregister.com/software/2023/12/18/apple-corellium-settle-ios-virtualization-case/1152994 |
| palera1n/checkra1n | Trên Apple hardware thật, jailbreak/bootchain exploit cho phép rootless/fakefs userland modification; tài liệu palera1n nêu rõ A11/iOS16 passcode/SEP limitations. | Vẫn là iPhone thật với bootchain/SEP/activation gốc; khác hẳn picasso không có Apple silicon root of trust. | **Medium**: cách inspect launchd/userland/rootfs và hiểu SEP dependency trên stock iOS. | Không transferable cho activation/attestation; không dùng tài liệu bypass activation làm hướng dẫn. | https://github.com/palera1n/palera1n/blob/main/docs/palera1n.1 ; https://docs.palera.in/installing-palera1n/ |
| UniXNU/HackiOS lineage trong repo | Boot iOS userland trên phần cứng không phải Apple, launch policy chọn lọc, keychain/keystore state adapter, persistent unencrypted Data. | Đúng miền vấn đề nhất: iOS ARM64 userland trên non-Apple SoC. | **High**: các bằng chứng về launchd, Data, keystore, offline jobs và runtime traces là baseline trực tiếp. | Không chứng minh iServices; nhiều thứ là bring-up hacks/insecure developer mode. | `docs/keystore-state-investigation.md`, `docs/commcenter-startup-investigation.md`, `docs/persistent-data-20g.md` |

**Tổng hợp prior art:** chưa có public prior art đáng tin nào chứng minh “iCloud/iMessage/App Store activation đầy đủ trên XNU port chạy phần cứng Qualcomm không phải Apple”. Do đó picasso phải tự tạo evidence chain theo từng bậc; không được lấy Hackintosh serial workflow hay jailbreak bypass làm mô hình.

## 7. Pháp lý, trust boundary và rủi ro

### 7.1 Boundary khái niệm

1. **Client-side/local**: file, plist, launchd state, daemon lifecycle, network stack, keychain backend, sandbox/entitlement, UI. Những phần này có thể inspect/instrument hợp pháp trên phần cứng của chính mình.
2. **Apple server-side**: Apple ID authentication, device registration, activation record, APNs delivery, IDS registration, App Store commerce/license validation. Nếu server từ chối, không có “patch userland” hợp pháp để thay thế sự chấp thuận đó.
3. **Secure hardware / DRM**: Secure Enclave, keybag/data protection, FairPlay, activation lock, attestation. Không vượt, không né, không giả mạo; chỉ quan sát hợp pháp và báo cáo failure boundary.

### 7.2 Rủi ro pháp lý/hợp đồng ở mức khái niệm

- iOS/iPadOS SLA là license có điều kiện; các text public hiện hành/historic nói phạm vi sử dụng gắn với Apple-branded device mà người dùng sở hữu/kiểm soát. Việc chạy trên Xiaomi là nghiên cứu không được Apple hỗ trợ và có rủi ro vi phạm điều khoản; đây không phải tư vấn pháp lý. Nguồn: Apple SLA portal và PDF iOS, ví dụ https://www.apple.com/legal/sla/ và https://www.apple.com/legal/sla/docs/iOS112.pdf.
- Apple Media Services terms yêu cầu compatible hardware/software và đặt Usage Rules; App Store/content là license/dịch vụ, không phải quyền sở hữu vô điều kiện. Nguồn: https://www.apple.com/legal/internet-services/itunes/us/terms.html.
- iCloud terms là agreement riêng cho Apple Account/iCloud. Nguồn: https://www.apple.com/legal/internet-services/icloud/us-en/terms.html.
- Corellium settlement không cấp quyền cho dự án này; nó chỉ là dữ liệu pháp lý/xã hội về security research trong một vụ việc cụ thể.

### 7.3 Rủi ro an toàn dữ liệu/tài khoản

- Data trên picasso là unencrypted developer storage; root SSH/dropbear có thể expose filesystem khi Wi-Fi hoạt động. Không dùng Apple ID chính, không lưu ảnh/tin nhắn/danh bạ thật, không nhập password vào log.
- Dùng tài khoản thử nghiệm do chính người dùng sở hữu, bật 2FA, không chứa payment method, và đổi mật khẩu sau thí nghiệm nếu có nghi ngờ rò rỉ.
- Server có thể throttle/lock account khi thấy môi trường bất thường; Dortania cũng cảnh báo trách nhiệm Apple ID. Chuẩn bị khả năng phải liên hệ Apple Support; không cố né bằng identity giả.
- Mọi test là RAM-boot (`fastboot boot`) như rule repo; không flash thêm, không ghi partition ngoài cơ chế persistent Data hiện có.

## 8. Lộ trình thí nghiệm an toàn cho picasso

Nguyên tắc chung: một biến mỗi lần; capture baseline trước; không patch để né server; không log secret/token/password; dừng ngay khi thấy hành vi có thể vi phạm DRM/activation boundary. “Rollback” ở đây chủ yếu là ngừng test/sign out/return to known release RAM boot; reset persistent Data là một thao tác riêng cần owner approval vì journal/Data identity.

| Bước | Input/hành động hợp pháp | Expected evidence nếu tiến triển | Failure interpretation | Rollback/safety |
|---|---|---|---|---|
| **E0. Inventory file read-only** | Boot known release hoặc dùng SSH hiện có; chạy lệnh read-only liệt kê `/System/Library/LaunchDaemons`, `/System/Library/xpc`, các path trong bảng; hash/size/mode/plist label. Không sửa file. | Manifest JSON/text trên host: path exists, plist Label/Program/ProgramArguments/MachServices, process visibility. | Thiếu file = rootfs/cryptex/staging issue; có file nhưng không exec = launch policy/dependency; UNKNOWN còn lại. | Không ghi; chỉ cần reboot RAM image cũ. |
| **E1. Daemon lifecycle visibility** | Cùng boot baseline, capture CDC + SSH `ps` lặp lại. So sánh exec lines với process còn sống sau 30/120/300s cho `akd/accountsd/amsaccountsd/apsd/identityservicesd/imagent/securityd/lockdownd/mobileactivationd`. | Bảng process × exec × alive × restart count × exit evidence. | Exec rồi biến mất = local dependency/crash; không exec = launchd/plist gate; alive nhưng no network = service/network boundary tiếp theo. | Không đổi hệ thống. Nếu log flood, giảm sampling, không kill daemon trừ khi cần freeze tạm thời theo rule repo. |
| **E2. Network/control baseline** | Từ UI/Safari hoặc shell hiện có, kiểm tra DNS/TLS tới các domain Apple công khai ở mức kết nối, không intercept nội dung. Có control `wifi=0/offline` nếu khả thi. | TCP/TLS handshake success/failure phân biệt rõ; timestamps tương quan daemon. | DNS fail/connect fail/TLS fail = network stack/cert/time; daemon không tạo connection = local service. | Không thay đổi cert store hay proxy MITM. |
| **E3. Mở Apple ID UI nhưng chưa đăng nhập** | Settings/Sign in UI trên thiết bị; capture screenshot/log. Không nhập credential. | UI mở được, không crash; các daemon account/auth được kích hoạt. | UI crash/trắng = local userland/framework; daemon không start = launch/XPC; network spinner ngay cả trước submit = endpoint/config issue. | Quay về home/reboot; không dữ liệu account nào được ghi. |
| **E4. Sign-in attempt bằng tài khoản thử nghiệm của chính người dùng** | Nhập credential trong UI chính thức; 2FA hợp lệ nếu được yêu cầu. Không bypass, không automation đoán OTP. Capture process/network/log metadata only. | Milestones: `akd`/`accountsd` alive; request ra Apple auth endpoint; UI chuyển bước/2FA; session/account record xuất hiện; không keychain fatal. | Lỗi trước network = local daemon/keychain/activation; network/TLS error = transport; server error/verification failed = server trust/account gate; success UI nhưng service sync fail = partial success. | Sign out nếu UI cho phép; đổi mật khẩu test account nếu nghi rò rỉ; không cố xoá evidence bằng destructive reset trong cùng task. |
| **E5. Activation/mobileactivation observation** | Chỉ quan sát trong/ sau sign-in hoặc Setup hợp lệ: process `mobileactivationd`, files/log metadata, error strings public. | Xác định được daemon có start, activation query được thử, success/failure boundary. | Không start = launch/policy; local crypto/keybag fail = G1; server refusal = hard boundary; UNKNOWN nếu không đủ log. | Không cố tạo activation record giả, không can thiệp activation lock. |
| **E6. Push registration observation** | Sau khi account/session có hoặc khi mở service yêu cầu push: quan sát `apsd` process lifetime và outbound connection metadata. Không đọc/né TLS payload. | `apsd` persistent; TCP/TLS connection ổn định; service-specific push registration error/success trong log. | `apsd` die = local; connection fail = network/time/cert; connected nhưng service không register = account/device/server gate. | Không chặn hoặc fake push server. |
| **E7. iMessage/IDS activation observation** | Mở Messages/iMessage setting với account test; bật toggle nếu UI hợp pháp cho phép. Quan sát `imagent`, `identityservicesd`, `apsd`, `keychain/securityd`. | Rõ bậc: IDS query attempted, registration pending, activation error cụ thể, hoặc activated. | Missing daemon/entitlement = local; keychain fail = G1; no push = G5/E6; server reject = hard boundary. Email-handle result tách riêng phone-number/carrier result vì CommCenter chưa có. | Tắt toggle/sign out nếu cần; không spam retry; không fake device identity. |
| **E8. App Store free-app observation** | Mở App Store, browse/search không cần purchase; sau đó thử một free app hợp pháp bằng account test. Quan sát `amsaccountsd`, store daemons, `installd`, `fairplayd`, networking. | Storefront render; account session; download start; install container/receipt; app launch. | Browse fail = network/storefront daemon; sign-in fail = E4; download fail = commerce/license/device gate; install fail = installd/container/codesign; DRM/license fail = hard boundary, không bypass. | Xoá app bằng UI nếu muốn; dừng nếu cần né DRM để tiếp tục. |
| **E9. Negative control** | Lặp lại một bước với network disabled hoặc account không đăng nhập. | Chứng minh marker nào là network/account dependent, tránh false attribution. | Nếu cùng lỗi trong control, khả năng là local/UI/daemon chứ không phải server. | Không ghi destructive. |

### Milestone markers nên dùng trong report vận hành

- `I0-INVENTORY`: path/plist/process inventory collected.
- `I1-DAEMON-ALIVE`: daemon selected sống >120s không restart loop.
- `I2-AUTH-UI`: Apple ID UI mở được.
- `I3-AUTH-ATTEMPT`: auth request được tạo (không log secret).
- `I4-AUTH-SESSION`: UI/report cho thấy signed-in session hợp lệ.
- `I5-APS-CONNECT`: `apsd` persistent + outbound TLS stable.
- `I6-IDS-QUERY`: IDS/identityservicesd thực hiện registration/query hợp pháp.
- `I7-IMESSAGE-STATE`: activation state/error được chứng minh.
- `I8-STORE-DOWNLOAD`: free app download/install/launch boundary được chứng minh.

## 9. Việc cụ thể nên làm trong repo sau này

Không thực hiện trong task này. Thứ tự đề xuất:

1. **Tạo công cụ inventory read-only** (ví dụ `scripts/picasso-iservices-inventory.py` hoặc harness SSH tương đương) để thu thập: existence/hash/size/mode của các path trong bảng; plist `Label`, `Program`, `ProgramArguments`, `MachServices`, `LimitLoadTo*`, `RunAtLoad`, `KeepAlive`; không ghi vào rootfs. Output nên là manifest có hash boot image/payload để tránh stale-evidence.
2. **Nâng cấp `PICASSO_EXEC` hoặc thêm filter iServices** trong patch kernel tương lai: hiện cap/flood bởi `xpcproxy`; cần per-service budget hoặc filter exact paths `accountsd`, `akd`, `amsaccountsd`, `apsd`, `mobileactivationd`, `identityservicesd`, `imagent`, `lockdownd`, `securityd`, `fairplayd.H2`, `installd`, `itunesstored`/`appstored` nếu tồn tại.
3. **Thêm process lifetime/exit marker cho selected names**: exec không đủ. Cần `PICASSO_PROC_EXIT`/sample `ps` timestamp, restart count, và marker alive sau 30/120/300s. Không log environment/arguments nếu có nguy cơ chứa token.
4. **Map plist label ↔ executable ↔ offline policy**: đặc biệt giải thích vì sao `com.apple.mobile.lockdown` và `com.apple.mobile.keybagd` nằm trong disabled list nhưng `/usr/libexec/lockdownd`/`keybagd` vẫn exec. Có thể label khác path, xpc on-demand, early-boot task, hoặc policy rewrite không như giả định; phải đo trước khi sửa.
5. **Không bật iServices jobs hàng loạt trong `runtime_enabled_jobs`**. Sau khi có evidence, mở rộng cơ chế `patches/picasso-runtime-jobs-xnu.patch` theo kiểu declarative/an-toàn cho một job mỗi lần. Candidate nghiên cứu sau này: `com.apple.mobile.lockdown`, `com.apple.mobile.keybagd`, `com.apple.bird`, `com.apple.syncdefaultsd`, `com.apple.mobileassetd`; nhưng candidate ≠ quyết định enable.
6. **Tăng AKS observability nhưng giữ privacy boundary**: hiện AKS log selector/result và không log key payload là đúng (`docs/keystore-state-investigation.md:98-100`). Cần map selector/result thành state machine và thêm counters cho securityd/accountsd/akd; không log key material, token, password, OTP.
7. **Network observability không intercept**: marker connect begin/end, errno, DNS resolution result, TLS handshake success/failure nếu có thể ở metadata level. Không MITM, không giải mã, không capture session token/cookie.
8. **Trustcache CDHash→path mapper**: trustcache chỉ chứa hash, không filename. Cần tool offline scan rootfs/dyld cache stock và chứng minh các binary iServices được module Apple trustcache cover. Module owner chỉ nên dùng cho binaries do repo thêm, không cần và không nên re-sign system daemons.
9. **Boot-image provenance**: mọi image thí nghiệm vẫn phải đi qua `scripts/picasso-release-test-image.py`/manifest như AGENTS rule; không splice payload cũ. Manifest cần ghi thêm experiment stage và expected marker nếu mở rộng tooling.
10. **Data-safety plan**: trước khi nhập account, cần quyết định chiến lược rollback persistent Data. Không nên coi `picasso-data-replace-20g` là reset switch vì journal/identity guard; nếu cần clean-state, đó phải là một task riêng có owner approval và validation.
11. **Metrics trong investigation log**: thêm section mới vào `docs/evidence/` khi bắt đầu test, với các marker `I0`…`I8` ở trên; mỗi claim phải kèm boot image hash, payload hash, args, process evidence và network state.
12. **Giữ ranh giới FairPlay/activation**: chỉ observe `fairplayd.H2`/activation errors ở metadata/log hợp pháp. Không viết patch né license, receipt, activation lock, server attestation.

## 10. Nguồn public và repo evidence

### Repo evidence chính

- `board.toml:9-18` — userland target iPhone10,3 iOS 16.7.16/20H392 và fetch trustcache.
- `scripts/picasso_target.py:28-53` — hash OS/SystemOS/launchd/root windows; chứng minh input stock được pin.
- `scripts/picasso_target.py:17-24` — kernel backend Darwin23/21H461 thay vì retail iPhone kernel.
- `board.toml:155-160,161-219,319-340` — runtime jobs, offline disabled jobs, trustcache pin, persistent unencrypted Data/ADT identity.
- `scripts/prepare-picasso-ram-data.py:37-47,247-276` — protected jobs gồm `apsd`, `nsurlsessiond`, `mobileactivationd`; cơ chế disabled plist.
- `patches/picasso-runtime-jobs-xnu.patch:136-146,260-286` — runtime rewrite chỉ thả `bluetoothd`/`wifid`, có marker `PICASSO_JOBS`.
- `scripts/make-picasso-adt.py:14-17,129-131,192-209,221-227` — không claim Apple device identity; unique-chip-id là software seed; security mode dev/AMFI policy.
- `docs/keystore-state-investigation.md:74-100` — AppleKeyStore adapter chỉ state, không secure storage/keychain; logging không capture key payload.
- `docs/persistent-data-20g.md:3-5` — Data unencrypted, không keybags/passcode/secure erasure.
- `HANDOFF-DEVIN.md:19-26,50-53` — SSH/dropbear, Launch Constraint bypass, trustcache owner composition.
- Runtime logs: `build/v48-releaseproc/v48.log:1932,2232,2269,2289,2290,2293,2351,2373,2434+`; `build/v43-releaseproc/v46.log:18448,22273`; `build/logs/audio-boot-20261127-075356.log:2057,2169,2204,2207,2209,2391,2463`.
- Parsed artifact facts (in-memory, không tạo file): `build/w22-final/payload.img` trustcache 3 modules như mục 3.1; gpuaddon 931 entries gồm SSH/WebKit/GPU; scratch Data chứa offline `disabled.plist` đúng danh sách.

### Public sources tốt nhất cho task này

- Dortania/OpenCore iServices — https://dortania.github.io/OpenCore-Post-Install/universal/iservices.html — chứng minh kinh nghiệm Hackintosh: account history và server-side validation rất quan trọng; liệt kê các identity fields của macOS. Dùng như khung phân tích, không dùng như hướng dẫn identity spoofing.
- Apple Platform Security — Secure Enclave: https://support.apple.com/guide/security/the-secure-enclave-sec59b0b31ff/web — chứng minh SEP là secure subsystem/hardware root-of-trust riêng.
- Apple Platform Security — Activation Lock: https://support.apple.com/guide/security/activation-lock-security-sec0f8dfd030/web và support article https://support.apple.com/en-us/108794 — chứng minh activation/Activation Lock liên quan Apple server và device/account linkage.
- Apple Developer APNs docs — https://developer.apple.com/documentation/usernotifications/sending-notification-requests-to-apns.md — chứng minh APNs dùng device token và provider server trust qua HTTP/2/TLS; không nói toàn bộ registration client-side nhưng làm rõ server-mediated trust.
- qemu-t8030 — https://github.com/TrungNguyen1909/qemu-t8030 và https://github.com/TrungNguyen1909/qemu-t8030/wiki/Project-status — chứng minh emulator milestones và restore incomplete.
- ChefKiss Inferno — https://github.com/ChefKissInc/QEMUAppleSilicon/ và https://chefkiss.dev/guides/inferno/running-restoring/ — chứng minh Apple ARM virtual device cần model SEP/NVRAM/effaceable/root/firmware riêng.
- palera1n docs — https://github.com/palera1n/palera1n/blob/main/docs/palera1n.1 và https://docs.palera.in/installing-palera1n/ — chứng minh rootless/fakefs và A11/SEP/passcode caveats trên Apple hardware thật.
- Corellium settlement coverage — https://www.theregister.com/software/2023/12/18/apple-corellium-settle-ios-virtualization-case/1152994 — chứng minh bối cảnh legal/security research của iOS virtualization; không phải legal authorization cho picasso.
- Apple SLA portal/PDF — https://www.apple.com/legal/sla/ và https://www.apple.com/legal/sla/docs/iOS112.pdf — nguồn điều khoản license iOS; cần đọc version cụ thể trước quyết định pháp lý.
- Apple Media Services terms — https://www.apple.com/legal/internet-services/itunes/us/terms.html — Usage Rules/compatible hardware/software.
- Apple iCloud terms — https://www.apple.com/legal/internet-services/icloud/us-en/terms.html — agreement riêng của iCloud/Apple Account.

## 11. Câu hỏi còn mở

1. `mobileactivationd` có thực sự exec trong một boot hiện tại không; nếu có thì nó fail ở local crypto/network hay server boundary nào?
2. Vì sao `lockdownd` và `keybagd` exec dù labels tương ứng nằm trong offline disabled list? Cơ chế launchd/xpcproxy nào tạo ra chúng và chúng có sống lâu không?
3. `apsd` có persistent và mở kết nối TLS ổn định không, hay chỉ xuất hiện thoáng qua trong thread sampler?
4. Chính xác keychain operations nào `akd/accountsd/amsaccountsd` cần trong sign-in attempt đầu tiên, và adapter AppleKeyStore hiện trả lỗi gì?
5. Server Apple phân biệt picasso ở tầng nào đầu tiên: missing activation record, invalid device identity, unsupported model/security state, keychain/attestation failure, hay account-risk score?
6. App Store trên iOS 16.7.16 dùng process split nào trên thiết bị này (`appstored`, `itunesstored`, AMS daemon khác)? Cần plist/path inventory thay vì giả định tên.
7. Email-handle iMessage có thể được test độc lập với phone-number/carrier activation không, hay IDS registration trên iOS 16 vẫn yêu cầu điều kiện device activation/push mà picasso chưa có?
8. Mức độ ảnh hưởng của `amfi_allow_any_signature=1`/`sheng-no-lc=1` đến validity của kết quả sign-in; có thể lặp lại test sau khi giảm các bypass local không?
