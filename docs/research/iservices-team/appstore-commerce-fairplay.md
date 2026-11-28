# App Store / commerce / FairPlay trên iOS 16 — phân tích cho UniXNU-picasso-kd439

Ngày: 2026-11-27  
Phạm vi: App Store, commerce, receipt/license, FairPlay, media-services và ranh giới installation/software-update. Không trùng phạm vi iMessage hay iCloud sync.

> **Ranh giới an toàn.** Tài liệu này chỉ phân tích kiến trúc, trust boundary và các thí nghiệm hợp pháp trên phần cứng/tài khoản của chính người dùng. Nó cố ý **không** hướng dẫn né FairPlay/DRM, crack license, giả mạo receipt/entitlement, vượt xác thực Apple, hay clone định danh thiết bị thật.

## Quy ước bằng chứng

- **FACT**: có nguồn Apple, mã nguồn/Darwin public, nghiên cứu đo trực tiếp, hoặc bằng chứng trong repo này.
- **INFERENCE**: suy ra hợp lý từ dấu vết public/class-dump hoặc từ phiên bản gần; cần kiểm chứng trên picasso.
- **UNKNOWN**: chưa có bằng chứng public đủ mạnh; không được coi là giả định làm việc.

## Kết luận nhanh

1. **FACT:** App Store không phải một app độc lập. Storefront là tầng UI/catalog; commerce/license đi qua một chuỗi AppleMediaServices/AuthKit/ADI/FairPlay; download/install đi qua `appstored`/`itunesstored`/`installd`/LaunchServices; execution đi qua AMFI và cơ chế encrypted Mach-O trong XNU.
2. **FACT:** receipt/JWS/transaction là artifact do Apple ký. Patch userland có thể thay đổi cách client hiển thị hoặc kiểm tra cục bộ, nhưng không thể tạo purchase ledger, license, receipt, AppTransaction hay transaction JWS hợp lệ phía server.
3. **FACT:** trên iPhone 8 chạy iOS 16.7.11 — rất gần iOS 16.7.16 mục tiêu — App Store provisioning và purchase traffic mang anisette riêng (`X-Apple-AMD*`), UDID/serial trong nhiều bước, FairPlay signing gắn UDID, và một trường `afds` trong yêu cầu `buyProduct` chứa signed blob kèm SEID và Basic Attestation System certificate chain; Leith nói signed blob này do NFC secure element tạo. **UNKNOWN:** trường attestation/SE này có bắt buộc với mọi purchase hay chỉ một số luồng/rủi ro.
4. **FACT(repo):** picasso hiện dùng userland iPhone10,3/iOS 16.7.16 nhưng kernel donor iPadOS 17.7.11/Darwin 23, Data unprotected, `keybagd` bị disable, `mobileassetd` và software-update daemons bị disable, `amfi_allow_any_signature=1`, và không có Secure Enclave/Apple manufacturing identity. Đây là các lệch fingerprint lớn so với một iPhone X thật.
5. **INFERENCE:** blocker lớn nhất không phải UI App Store mà là **chuỗi identity → activation/attestation → account session → license/receipt → FairPlay key/decryption**. Có thể storefront/search tiến xa hơn, nhưng download free/paid và chạy app có FairPlay có xác suất thấp nếu activation/BAA/keybag/FairPlay daemon không lành.

## Mục lục

1. [Baseline picasso và giới hạn bằng chứng](#1-baseline-picasso-và-giới-hạn-bằng-chứng)
2. [Kiến trúc App Store trên iOS 16](#2-kiến-trúc-app-store-trên-ios-16)
3. [Bậc chức năng và phụ thuộc](#3-bậc-chức-năng-và-phụ-thuộc)
4. [Trust boundary](#4-trust-boundary)
5. [Quan hệ identity/account/push/receipt/FairPlay/attestation](#5-quan-hệ-identityaccountpushreceiptfairplayattestation)
6. [Phân biệt lỗi bằng log hợp pháp](#6-phân-biệt-lỗi-bằng-log-hợp-pháp)
7. [Ý nghĩa cụ thể cho picasso](#7-ý-nghĩa-cụ-thể-cho-picasso)
8. [Checklist thí nghiệm an toàn theo bậc](#8-checklist-thí-nghiệm-an-toàn-theo-bậc)
9. [Câu hỏi còn mở](#9-câu-hỏi-còn-mở)
10. [Nguồn](#10-nguồn)

---

## 1. Baseline picasso và giới hạn bằng chứng

### 1.1 Bản dựng mục tiêu

**FACT(repo):** `board.toml` ghim userland `iPhone10,3`, iOS `16.7.16`, build `20H392`, device class `d22ap`, chip ID của IPSW `0x8015`; đồng thời kernel backend là donor `iPad7,1` iPadOS `17.7.11`/build `21H461` (Darwin 23). `[payload.adt]` lại ghi `chip_id = "7250"`, `iphone_identity = true`, `unique_chip_id = "required"`.

Hệ quả quan trọng:

- **FACT:** Apple User-Agent quan sát được trên iOS 16.7.11 có dạng `AppStore/3.0 iOS/16.7.11 model/iPhone10,1 hwp/t8015 build/20H360` và CFNetwork/Darwin tương ứng `Darwin/22.6.0` [13].
- **INFERENCE:** picasso có thể lộ một fingerprint lai: iOS 16.7.x userland nhưng kernel Darwin 23.x, product iPhone10,3 nhưng platform/chip/ECID không phải Apple t8015. Server không cần “reverse engineer” picasso; chỉ cần so sánh tính nhất quán của các trường đã gửi.
- **UNKNOWN:** Apple có hard-fail chỉ vì mismatch Darwin/hwp/chip hay không. Không có tài liệu public nào công bố rule server.

### 1.2 Tình trạng security/storage trong repo

**FACT(repo):**

- `board.toml` disable `com.apple.mobile.keybagd`, `com.apple.mobileassetd`, `com.apple.mobile.softwareupdated`, `com.apple.softwareupdateservicesd`, `com.apple.nfcd` và `com.apple.nfrestore`.
- Các label `com.apple.appstored`, `com.apple.itunesstored`, `com.apple.amsaccountsd`, `com.apple.amsengagementd`, `com.apple.adid`, `com.apple.fairplayd.A2`, `com.apple.mobileactivationd`, `com.apple.apsd` **không** nằm trong offline disable list.
- Boot args hiện có `amfi_allow_any_signature=1`; tài liệu handoff ghi thêm bypass launch constraint `sheng-no-lc=1` trong một số image.
- `docs/persistent-data-20g.md` nói rõ Data là “unencrypted development storage”, không implement keybags/passcodes/secure erasure.
- `docs/keystore-state-investigation.md` nói adapter chỉ trả lời state queries cho môi trường unprotected, reject keybag handle queries và mọi key operation; không claim secure storage/keychain hoạt động.
- `drivers/NativeMobileDisplay/boot-progress/BootWatchdogPolicy.c` ghi quan sát hardware cũ: `com.apple.fairplayd.A2` là KeepAlive nhưng exit ngay, 22 lần launch trong 6 phút. Đây là bằng chứng lịch sử trong bring-up, không phải bằng chứng trạng thái hiện tại.

### 1.3 Phiên bản nguồn ngoài

- Nghiên cứu mạng gần nhất: iPhone 8 (`iPhone10,1`) iOS **16.7.11**/20H360 [13][14]. Target picasso là iPhone X (`iPhone10,3`) iOS **16.7.16**/20H392. Cùng generation t8015 và cùng nhánh iOS 16.7, nên rất relevant, nhưng vẫn cần kiểm chứng theo phiên bản exact.
- Class-dump AppStoreDaemon/iTunesStore public chi tiết nhất tìm được là iOS **12.4** [16][17]. Sự tồn tại của các daemon/framework trên iOS 16 được xác nhận qua database/sysdiagnose và diff IPSW [15][18], nhưng interface chính xác có thể đã đổi.

---

## 2. Kiến trúc App Store trên iOS 16

### 2.1 Sơ đồ tổng quát

```text
User/SpringBoard
   |
   v
AppStore.app (UI, search, product page, account UI)
   | XPC/private frameworks
   v
AppleMediaServices / AppleMediaServicesUI
   |-- AuthKit/akd + accountsd/amsaccountsd       (Apple Account session)
   |-- adid / anisette                           (device-auth headers)
   |-- Mescal/Absinthe/FairPlay signing paths    (commerce signing)
   |
   v
appstored (AppStoreDaemon)
   |-- Purchase/Updates/Library/PurchaseHistory/IAPHistory services
   |-- job/download orchestration, push hooks, receipts
   |
   +--> itunesstored (legacy/media/store services, downloads, DRM, StoreKit backend)
   |
   +--> installcoordinationd/installd
           |-- extraction/placement/update/uninstall
           |-- containermanagerd data containers
           |-- lsd registration -> SpringBoard icon
           |-- AMFI/amfid/CoreTrust signature enforcement
   |
   v
kernel/XNU + FairPlay components
   |-- encrypted Mach-O page-in / missing-key failure
   |-- receipt/AppTransaction is separate from FairPlay executable decryption

Server planes:
   catalog/search/assets: *.apps.apple.com, *.itunes.apple.com, *.mzstatic.com
   auth/account:          gsa/gsas/auth.itunes endpoints
   purchase/license:      *-buy.itunes.apple.com, store bag/config, asset CDN
   activation/attestation: albert.apple.com, humb.apple.com, tbsc.apple.com
   push:                  *.push.apple.com
```

Sơ đồ là **INFERENCE** tổng hợp; các ô có căn cứ khác nhau ở các mục dưới.

### 2.2 UI/catalog plane

**FACT:** App Store UI trên thiết bị gửi User-Agent `AppStore/3.0`, lấy catalog/search từ các host `amp-api-edge.apps.apple.com`, `amp-api-search-edge.apps.apple.com`, dùng token từ `sf-api-token-service.itunes.apple.com`, và tải nội dung/static từ hệ `itunes`/`mzstatic` [13][14][8].

**FACT:** Leith đo trên iOS 16.7.11: khi chặn telemetry/ads (`xp.apple.com`, `ca.iadsdk.apple.com`) người dùng vẫn mở App Store, xem, search, install và open apps [14]. Điều này tách “core storefront/commerce” khỏi analytics/ads.

**FACT:** Apple chính thức liệt kê `*.itunes.apple.com`, `*.apps.apple.com`, `*.mzstatic.com`, `itunes.apple.com` là host cần cho install/update apps [8]. Apple cũng nói các dịch vụ Apple fail nếu bị HTTPS interception/SSL inspection [8].

### 2.3 Account/commerce plane

Thành phần chính:

| Thành phần | Vai trò kiến trúc | Bằng chứng |
|---|---|---|
| `akd` / AuthKit | Apple Account authentication/session, GrandSlam/anisette client | Leith thấy provisioning GrandSlam và gọi `ADIOTPRequest` từ `akd` [13]; path trong entitlement DB |
| `accountsd` | account framework/store chung | daemon/path public [15] |
| `amsaccountsd` | account/cache riêng của AppleMediaServices | path `/System/Library/PrivateFrameworks/AppleMediaServices.framework/amsaccountsd`, user `mobile` [15] |
| AppleMediaServices | bag/config, auth tasks, purchase/commerce helpers, metrics, push parsing, URL security | class names `AMSAuthenticateTask`, `AMSBag*`, `AMSAnisette`, `AMSMescal*`, `AMSPush*` trong iOS 12.4 [17]; continuity là inference |
| `adid` | sinh anisette `X-Apple-I-MD*` và `X-Apple-AMD*`; lưu state trong `adi.pb`; state bound UDID. Khi start nó đọc UDID/`adi.pb`, gọi FairPlayIOKit selectors 22/23/26 và kiểm tra virtual machine | đo/decompile trên iOS 16.7.11 [13] |
| `appstored` | daemon App Store hiện đại; orchestration purchase/update/library/download | path và class interfaces [15][16] |
| `itunesstored` | legacy store/media/purchase/download/DRM backend | path [15], class inventory iOS 12.4 [17], process split trong writeup 2013 [20] |
| `storekitd` | broker StoreKit/IAP | user-agent `com.apple.storekitd` trong traffic token của Leith [14]; iOS 18 public bug report ghi XPC service `com.apple.storekitd` [21]. **UNKNOWN:** path exact trên iOS 16. |

**FACT:** Leith quan sát App Store có anisette riêng: `X-Apple-AMD-M`/`X-Apple-AMD`, được provision qua `auth.itunes.apple.com/auth/v1/otp/1.5/{verify,finish}`, với `guid` là UDID; state nằm trong slot khác với AuthKit anisette [13].

**FACT:** cùng nghiên cứu cho thấy App Store FairPlay code lấy hardware info bằng `AMSFairPlayGetHardwareInfo`; trong `itunesstored` nó trả về 20-byte đúng UDID, và FairPlay signatures của App Store gắn với UDID [13].

**INFERENCE:** commerce không chỉ là “login username/password”. Nó là một chứng chỉ/session stack nhiều lớp: Apple Account session + anisette device proof + FairPlay signing + có thể attestation/chống fraud. Do đó chỉ có cookie/session không đủ mô tả trạng thái thiết bị.

### 2.4 `appstored` và `itunesstored`: phân chia hợp lý

**FACT:** forensic index ghi:

- `appstored`: `/System/Library/PrivateFrameworks/AppStoreDaemon.framework/Support/appstored`, user `mobile`, “provides support for App Store” [15].
- `itunesstored`: `/System/Library/PrivateFrameworks/iTunesStore.framework/Support/itunesstored`, user `mobile` [15].

**FACT(iOS 12.4 class-dump):** `appstored` export XPC service client với các service:

- updates
- purchase
- personalization
- purchase history
- library
- IAP history
- diagnostic
- crossfire [16]

Cùng class inventory có các khối `DownloadAgent`, `JobAgent`, `PurchaseManager`, `AppReceiptRefreshOperation`, `DownloadDRMOperation`, `FairPlayDecryptSession`, `InstallDownloadOperation`, `KeybagRequestOperation`, `PushService`, `SoftwareUpdateManager`, `UpdatesService` [17].

**FACT(iOS 12.4 class-dump):** `itunesstored` có các lớp tương tự/legacy cho purchase/download/media như `PurchaseOperation`, `PurchaseController`, `InstallSoftwareDownloadOperation`, `DownloadDRMOperation`, `FairPlayDecryptFileOperation`, `KeybagSyncOperation`, `SKPaymentQueueClient`, `ReceiptRefreshOperation`, `UpdateAllMIDBasedSINFsOperation` [17].

**INFERENCE:** đến iOS 16, `appstored` là điều phối app-centric hiện đại, còn `itunesstored` giữ backend store/media/DRM/legacy StoreKit. Ranh giới exact không còn giống 12.4; không nên giả định kill/replace một daemon là đủ để cô lập commerce.

### 2.5 Download/installation boundary

**FACT:** tài liệu reverse/public thống nhất `installd` là daemon xử lý install/unpack/update/remove; app được đặt trong bundle container và data container do `containermanagerd` quản; LaunchServices (`lsd`) đăng ký app để SpringBoard hiển thị/launch [19][22]. `installcoordinationd` tồn tại trong `InstallCoordination.framework` và class-dump `appstored` có nhiều interface `IXAppInstallCoordinator*` [15][17].

Chuỗi hợp lý:

1. `appstored` hoàn tất purchase/license/asset manifest và download job.
2. Nó yêu cầu install coordination/installd đặt bundle, validate, update/restore.
3. `containermanagerd` tạo container dữ liệu.
4. `lsd` đăng ký application proxy; SpringBoard dùng database này cho icon/launch.
5. AMFI/kernel/CoreTrust kiểm tra signature khi exec/map; `amfid` xử lý validation userland khi cần.

**INFERENCE:** nếu icon không xuất hiện sau download, lỗi có thể nằm ở install/LS thay vì commerce. Repo picasso đã có ít nhất một vấn đề tương tự với system content: probe ghi `lsd` build database trước khi `/System/Cryptexes/OS` reachable và phải drop store một lần để rebuild [repo]. Đây là minh họa loại failure, không phải bằng chứng App Store hiện lỗi y hệt.

### 2.6 Licensing/receipts/StoreKit 2

**FACT(Apple):** khi user install app từ App Store, app bundle chứa receipt được Apple ký; validate local gồm decode PKCS#7, verify chain tới Apple root, bundle id/version, và device hash [3]. Receipt production luôn hiện diện trên iOS/iPadOS production, nhưng sandbox/TestFlight có quy tắc khác [4].

**FACT(Apple):** `verifyReceipt` là deprecated; Apple khuyến nghị App Store Server API, AppTransaction/Transaction JWS, và App Store Server Notifications V2 [4][7].

**FACT(Apple):** `AppTransaction` xuất hiện từ iOS 16.0, là thông tin purchase/download của app được App Store ký bằng JWS và có `deviceVerification`, `deviceVerificationNonce`, `refresh()` từ server [5]. `Transaction` từ iOS 15 đại diện IAP, cũng được ký JWS và có device verification [6].

**IMPORTANT DISTINCTION — FACT/INFERENCE:**

- Receipt/AppTransaction/Transaction là **proof of commerce**.
- FairPlay/encrypted Mach-O là **content/code protection**.
- Có receipt không đồng nghĩa binary decrypt được; decrypt được cũng không thay thế receipt/JWS cho app/server của developer.
- `verifyReceipt`/`App Store Server API` là API cho developer/server của app, **không phải** API public để một thiết bị tự mua/download app từ storefront.

### 2.7 FairPlay/encrypted executable

**FACT(Darwin/XNU):** `bsd/kern/mach_loader.c` xử lý `LC_ENCRYPTION_INFO`/`_64`; nếu `set_code_unprotect()` trả `LOAD_DECRYPTFAIL`, kernel tạo exit reason `EXEC_EXIT_REASON_FAIRPLAY_DECRYPT` và kill tiến trình [18]. Đây là bằng chứng mạnh nhất về failure mode “missing FP keys”.

**FACT(public Mach-O):** encrypted range được mô tả bởi `cryptoff`, `cryptsize`, `cryptid`; `cryptid=1` thường biểu thị FairPlay encryption trong phân tích public [23]. Apple không công bố spec đầy đủ của FairPlay app encryption, SINF/SUPF hay key derivation.

**FACT(repo):** `com.apple.fairplayd.A2` từng exit-loop trong hardware bring-up. **UNKNOWN:** label/version daemon exact trên userland 20H392 hiện tại (`A2`, `H2`, hoặc khác) và trạng thái hiện tại sau các thay đổi boot.

**INFERENCE:** picasso có thể fail ở 3 điểm khác nhau:

1. không nhận được license/key metadata hợp lệ trong download;
2. FairPlay daemon/kernel driver không sẵn sàng;
3. binary đến được execution nhưng XNU kill vì thiếu FP keys.

Không nên gộp chung thành “DRM lỗi”.

### 2.7.1 FairPlay Streaming/media playback khác FairPlay app binary

**FACT(Apple):** FairPlay Streaming (FPS) là cơ chế bảo vệ media HLS: nội dung được encrypt, key được trao đổi qua một Key Server Module do content provider triển khai, và client dùng cơ chế content-key của nền tảng Apple. Apple cung cấp tài liệu/debugging FPS và HLS content-protection công khai: https://developer.apple.com/streaming/fps/ , https://developer.apple.com/library/archive/technotes/tn2454/_index.html , https://developer.apple.com/documentation/http-live-streaming/using-content-protection-systems-with-hls.

**DISTINCTION — FACT/INFERENCE:** FPS media playback không đồng nhất với encrypted App Store executable. Một bên là content key do KSM của nhà cung cấp phát hành cho playback session; bên kia là license/key metadata và kernel page-in của Mach-O app. Chúng có thể chia sẻ một phần tên gọi/daemon/device trust, nhưng mức chia sẻ exact trên iOS 16 là **UNKNOWN**. Vì vậy không nên dùng kết quả phát video DRM để kết luận App Store binary sẽ chạy, hoặc ngược lại.

### 2.8 AMFI/codesigning boundary

**FACT(Apple):** iOS yêu cầu executable code được ký bằng certificate do Apple cấp; kernel kiểm soát process nào được chạy, và runtime page-level signature checks ngăn app bị sửa [1][2].

**FACT(public security writeups):** AppleMobileFileIntegrity là kernel/MACF enforcement; `amfid` là userland daemon hỗ trợ validation, CoreTrust tham gia đánh giá CMS/certificate/trust [22][24].

**INFERENCE:** `amfi_allow_any_signature=1` trên picasso có thể giúp bring-up local execution, nhưng nó đồng thời làm môi trường khác hẳn stock. Quan trọng hơn: nó chỉ nới local execution policy; không tạo ra App Store receipt, license, anisette state, activation record hay FairPlay keys hợp lệ.

### 2.9 Software update boundary

**FACT:** Apple tách secure OS software update khỏi app commerce. OS update dùng signed/personalized image/manifest và các daemon như `mobileassetd`/software-update stack; Apple Platform Security có chương secure software updates riêng [12]. `board.toml` hiện disable `mobileassetd`, `mobile.softwareupdated`, `softwareupdateservicesd`.

**INFERENCE:** app updates trong App Store là artifact app/license/download do `appstored` điều phối; OS update là Image4/TSS/personalization theo ECID và không nên nằm trong lộ trình test App Store. Với picasso, OS update Apple gần như chắc chắn không phải mục tiêu khả thi vì không có chain activation/ECID Apple hợp lệ; nhưng nó cũng không cần thiết để đánh giá storefront.

---

## 3. Bậc chức năng và phụ thuộc

### 3.1 Bảng capability × component × server dependency × hard blocker × picasso feasibility

| Capability | Local component chính | Server dependency | Account/push/device/receipt/FairPlay/attestation | Hard blocker điển hình | Picasso feasibility |
|---|---|---|---|---|---|
| Mở storefront, Today/Games/Apps | `AppStore.app`, AMSUI, AMS bag/token, network stack | Catalog/token/assets: `*.apps.apple.com`, `*.itunes`, `*.mzstatic` | Account: không cần cho browse. Push: không core. Device: vẫn gửi device/model/anisette trong nhiều request. Receipt/FairPlay: không. Attestation: không có bằng chứng bắt buộc cho browse. | DNS/TLS/time sai, daemon UI crash, pinning/network interception, server từ chối fingerprint/catalog. | **Trung bình–cao** nếu Wi-Fi/ TLS/process lành. Đây là bậc nên test đầu. |
| Search/xem app page/reviews | như trên; `promotedcontentd`/ads có thể chạy song song | Search/catalog endpoints; static assets | Account: không bắt buộc để xem cơ bản. Ads/telemetry có thêm identifiers nhưng không core. | Catalog API reject, Jet/render component lỗi, WebKit/networking stack. | **Trung bình–cao**. Có thể chặn analytics mà vẫn search theo Leith [14]. |
| Đăng nhập Apple Account/Media & Purchases | Settings/AppStore UI, `akd`, `accountsd`, `amsaccountsd`, `adid`, `securityd`/keychain, `mobileactivationd` | `gsa/gsas`, `auth.itunes.apple.com`, có thể BAA/humb trong provisioning | Account: bắt buộc. Push: không core nhưng notification/2FA có thể dùng. Device identity/anisette: rất quan trọng. Receipt/FairPlay app: chưa. Attestation: possible/high-risk. | Apple ID/2FA fail, device không được tin, activation/anisette state không hợp lệ, keybag/keychain local fail. | **Thấp–trung bình**. Đây là gate lớn đầu tiên. |
| Tải app free lần đầu | AppStore UI -> `appstored` purchase/download job -> `itunesstored`/download -> `installd`/LS | `buyProduct`/license/order, asset manifest/CDN, store bag | Account: bắt buộc theo quan sát Apple/Leith. Push: ancillary. Device identity: có. Receipt/AppTransaction: server phát hành. FairPlay: package/license path. Attestation: possible trong `buyProduct` (`afds`). | Server reject license/purchase; thiếu payment/unpaid order ngay cả free trong một số tình trạng; download/install daemon fail; FairPlay/keybag fail. | **Thấp**. Có thể đến nút Get nhưng fail sau purchase/license. |
| Tải lại app đã mua/đã từng download | `appstored` purchase history/library/restore, `itunesstored`, `installd` | Purchase history/ownership + asset/license | Account: bắt buộc. Payment: thường không cần nếu đã sở hữu. Receipt/AppTransaction/FairPlay: có. Attestation: UNKNOWN. | Ownership không nhận, license không phát lại, asset variant không tương thích device/build. | **Thấp–trung bình**, có thể dễ hơn acquisition mới nếu ledger đã có, nhưng vẫn license/device dependent. |
| Mua app trả phí | UI + AMS commerce + `appstored` + payment sheet/biometric/passcode như cấu hình | Commerce/payment/fraud/risk, Apple Account billing, receipt/JWS issuance | Account/payment region: bắt buộc. Push: không core. Device identity/anisette/FairPlay signing: có. Attestation: high-risk/possible. | Payment method/region mismatch, fraud/risk reject, server không chấp nhận device/attestation. | **Rất thấp**; không nên là milestone đầu và chỉ test khi user chấp nhận chi phí. |
| In-app purchase | app + StoreKit API -> `storekitd`/store backend -> AMS/App Store server | product lookup, purchase, JWS transaction, App Store Server Notifications cho developer | Account: bắt buộc. Receipt/Transaction JWS: server ký. Device verification: có trong StoreKit 2. Attestation: UNKNOWN. | `storekitd` XPC fail local, account/session fail, server reject, app không trust JWS/receipt. | **Rất thấp** trước khi free download lành. |
| Chạy app đã cài có DRM/license | XNU Mach-O loader, FairPlayIOKit/fairplayd, AMFI/CoreTrust/amfid, app bundle/receipt | Thường không cần network mỗi lần chạy sau khi install/license hợp lệ; một số app tự validate online | Account runtime: thường không. Push: không. Receipt: local artifact. FairPlay keys/license: bắt buộc nếu binary encrypted. Attestation runtime: không có bằng chứng phổ biến. | `EXEC_EXIT_REASON_FAIRPLAY_DECRYPT`, missing keys, signature/trust fail, app receipt validation fail. | **Rất thấp/UNKNOWN** vì fairplayd từng exit-loop và không có keybag/SEP thật. |
| Cập nhật app | `appstored` UpdatesService/jobs, purchase history, download/install | update catalog/ownership/license/assets | Account: thường cần session/ownership. Push: scheduling/notification ancillary. Receipt/FairPlay: có. Attestation: UNKNOWN. | ownership/update manifest reject, local install/LS fail, network constraint. | **Thấp** cho đến khi redownload/download free lành. |
| OS software update | `mobileassetd`, `softwareupdated`, `softwareupdateservicesd`, Image4/TSS | Apple update signing/personalization theo device/ECID | Device/activation/ECID cực mạnh; không phải commerce | không phải mục tiêu picasso; signed manifest không có cho Qualcomm identity | **Không khả thi/không liên quan milestone App Store**. |

### 3.2 Nhận định theo bậc

- **Storefront/search là bậc dễ nhất**, nhưng không vô danh hoàn toàn: ngay cả chưa login, Leith thấy token vẫn được fetch với device identifier `X-Apple-AMD-M` [14].
- **Download free không phải “anonymous file download”.** Apple user guide nói cần internet và Apple Account để dùng App Store/download apps [9]; Leith cũng quan sát installation bị chặn cho tới khi login [14].
- **Payment không chỉ ảnh hưởng paid app.** Apple nói có thể cần payment method để download/update một số free apps, và unpaid order có thể chặn cả download free [10]. Vì vậy lỗi free app không tự động loại trừ account billing.
- **Push không được chứng minh là hard dependency của download cơ bản.** Nó rõ ràng nằm trong hệ thống App Store/AMS cho notification, Ask to Buy/family/purchase intent, badge/update hints; nhưng public evidence chưa nói core purchase không thể hoàn tất nếu APNs down. Ghi **UNKNOWN**, không làm giả định blocker chính.

---

## 4. Trust boundary

### 4.1 Client-side có thể thay đổi/quan sát hợp pháp

**FACT/INFERENCE:** các thứ sau nằm trong client và có thể bị cấu hình/patch ảnh hưởng hành vi cục bộ:

- UI có hiển thị nút/error hay không.
- Launchd job có chạy hay không.
- DNS/network route, firewall, proxy hợp pháp.
- local install placement, LaunchServices registration, container creation.
- AMFI/codesign enforcement nếu kernel đã bị sửa cho research.
- app có tự enforce receipt/license nghiêm hay không (trong app của chính developer; không phải việc nên patch trên app người khác).

Những thay đổi này có thể làm hệ thống “tiến xa hơn” trong lab, nhưng không thay đổi truth phía Apple.

### 4.2 Server-side không thể thay bằng patch userland

**FACT/INFERENCE:** các truth sau do Apple server giữ/ký hoặc phụ thuộc manufacturing record; một số format/license là reverse-engineered và không có spec Apple public:

1. Apple Account session, 2FA, DSID/ADSID, purchase/billing state.
2. Purchase ledger/ownership, license grant, download permission.
3. Receipt PKCS#7/AppTransaction/Transaction JWS do Apple ký.
4. App/media asset manifest và FairPlay license metadata được phát hành cho device/account.
5. Activation record, UCRT/account token/FairPlayKeyData, manufacturing lookup.
6. BAA/attestation certificate: Apple chính thức nói server validate UIK/UCRT/SIK và manufacturing record; nếu không nhận ra genuine Apple hardware thì không cấp attestation [11].
7. Push registration/certificate do activation/APNs cấp.
8. OS Image4 personalization theo ECID.

**Kết luận:** patch userland chỉ có thể che lỗi cục bộ hoặc thay đổi cách client xử lý artifact; nó không thể tạo artifact server-signed hợp lệ. Bất kỳ “thành công” nào dựa trên giả artifact sẽ không tương đương App Store thật và nằm ngoài phạm vi hợp pháp/an toàn của dự án này.

### 4.3 Ranh giới receipt validation

**FACT(Apple):** receipt local có chain-of-trust và device hash; developer có thể validate local hoặc trên server của họ [3][4]. StoreKit 2 JWS cũng có device verification [5][6].

**INFERENCE:** client-side receipt validation không phải root of trust tuyệt đối trên thiết bị bị modified, vì attacker kiểm soát device có thể patch validator. Root of truth bền là server-side signed data và ledger. Đây là lý do Apple khuyên validate transaction trên server cho IAP/subscription.

---

## 5. Quan hệ identity/account/push/receipt/FairPlay/attestation

### 5.1 Apple ID/account/payment/region

**FACT(Apple):** mua apps/media/subscriptions trả phí cần Apple Account và payment method hợp lệ; payment methods phụ thuộc country/region. Ngay cả một số free app download/update cũng có thể bị yêu cầu payment method. Billing address/payment region mismatch là nguyên nhân decline phổ biến [10].

**FACT(Apple):** availability của media/apps cũng phụ thuộc country/region [10].

**INFERENCE:** nếu storefront mở được nhưng account không sign-in hoặc purchase bị reject, cần phân biệt:

- account credentials/2FA;
- payment/billing region;
- server-side fraud/risk/device trust;
- local token/keychain storage.

### 5.2 Device model/SN/UDID/ECID/MAC

**FACT:** trên iPhone 8/iOS 16.7.11, UDID 40 hex là SHA-1 của serial number + ECID decimal + Wi-Fi MAC + Bluetooth MAC; UDID/serial đi trong nhiều request Apple ID/App Store, và hai anisette machine IDs đều bound vào UDID [13].

**FACT:** trong nghiên cứu Leith, activation exchange của chính iPhone 8/iOS 16.7.11 **không** được capture; cấu trúc request cho thiết bị này được suy ra từ binaries/public descriptions. Tác giả capture một activation request iPhone SE 2/iOS 18.5 qua USB: `ActivationInfoXML` được FairPlay-sign, chứa product/board/chip/build, serial/UDID/ECID/MAC/cellular identifiers và proof gồm FairPlay signature + attestation Secure Enclave keys. Activation record lưu trên iPhone 8 có cùng các trường credential chính (`DeviceCertificate`, UCRT, AccountToken, `FairPlayKeyData`) [13].

**FACT(repo):** picasso cố trình bày personality `iPhone10,3` nhưng platform thật là Qualcomm SM7250. `[payload.adt]` có `chip_id="7250"` và `unique_chip_id="required"`.

**INFERENCE:** đây là mâu thuẫn structural: nếu services lấy identity từ personality, server thấy mismatch với manufacturing/boot proof; nếu lấy từ ADT thật, nó không hợp lệ cho iPhone10,3. Không có cách patch userland “sạch” để biến điều này thành genuine Apple hardware.

### 5.3 Push token/certificate

**FACT/INFERENCE:** activation record chứa `DeviceCertificate` do Apple iPhone Device CA cấp, được quan sát dùng như push certificate trong iMessage/FaceTime registration; Leith đánh dấu nguồn push token qua APNs là inferred, không phải capture trực tiếp [13].

**FACT/INFERENCE:** App Store/AMS có push hooks (`AMSPush*`, `PushService`, purchase-intent/family flows trong class inventory) [17]. Tuy nhiên hard dependency của push với download cơ bản là **UNKNOWN**.

**INFERENCE cho picasso:** nếu activation không thật, APNs identity có thể không hình thành; nhưng nên xem đây là failure song song/triệu chứng của activation stack, không phải blocker đầu tiên cần chứng minh cho storefront.

### 5.4 Certificate/receipt/AppTransaction

**FACT(Apple):** receipt/AppTransaction/Transaction đều là Apple-signed artifacts [3][5][6].

**FACT:** receipt device hash trên iOS được tính từ `identifierForVendor` theo tài liệu Apple, không phải trực tiếp UDID phần cứng [3]. Điều này không làm receipt independent khỏi commerce server: server vẫn quyết định phát hành artifact và ghi purchase ledger.

### 5.5 FairPlay

**FACT:** activation record chứa `FairPlayKeyData`; activation request được ký bằng FairPlay certificate và chứa attestation của Secure Enclave keys [13].

**FACT:** App Store purchase signing trong AppleMediaServices lấy UDID qua FairPlay hardware info [13].

**INFERENCE:** FairPlay ở đây có ít nhất ba vai trò khác nhau:

1. device/activation cryptography;
2. purchase/request signing hoặc metadata license;
3. encrypted executable/media decoding.

Thất bại ở một vai trò không chứng minh vai trò kia đã được test. Ví dụ sign-in fail trước khi purchase không nói gì về runtime decryption.

### 5.6 Attestation/BAA

**FACT(Apple):** trong attestation process, Secure Enclave tạo hardware-bound key và hardware attestation gồm logic-board identifiers, hashes sepOS/LLB/OS Image4 manifests, ECID/ChipID và freshness code; server validate UIK/UCRT/SIK, manufacturing record và component identifiers. Nếu không nhận ra genuine Apple hardware thì không cấp attestation [11].

**FACT:** Leith thấy BAA certificates được gửi tới Apple ID/iCloud/Key Transparency/App Store contexts; trong App Store `buyProduct`, trường `afds` là hex DER SET chứa một signed blob có SEID và Basic Attestation System certificate chain [13]. Cùng phần limitations của paper nói signed blob trong `afds` do NFC secure element tạo và format bên trong chưa decode được [13].

**UNKNOWN:** Apple có yêu cầu BAA/attestation cho mọi App Store download free không, hay chỉ một số purchase/risk flows. Không có public rule.

**INFERENCE:** cho picasso, đây là hard blocker tiềm năng lớn nhất vì không có Secure Enclave Apple, SIK/UCRT manufacturing chain, hay activation record genuine. Ngay cả khi storefront anonymous làm việc, commerce có thể dừng ở đây.

### 5.7 Hackintosh prior art: hữu ích nhưng không tương đương

**FACT:** tài liệu OpenCore/Dortania về iServices trên macOS nhấn mạnh identity phải coherent/persistent (`MLB`, `ROM`, `SystemProductName`, `SystemSerialNumber`, `SystemUUID`), interface `en0` built-in, và lịch sử/trust của Apple Account [27].

**INFERENCE:** bài học chuyển sang picasso ở mức khái niệm là Apple services không chỉ kiểm tra password; chúng đánh giá tính nhất quán/lâu dài của device identity và account trust. Tuy nhiên đây **không phải** evidence cho khả năng pass commerce trên iOS non-Apple: macOS Hackintosh không có chuỗi iOS `mobileactivationd` → UCRT/SIK manufacturing record → App Store anisette/FairPlay executable decryption giống iPhone. Do đó Hackintosh chỉ là prior art về device-identity sensitivity, không phải proof-of-feasibility cho picasso.

---

## 6. Phân biệt lỗi bằng log hợp pháp

Nguyên tắc: chỉ dùng thiết bị/account/network của chính mình; không bypass certificate pinning, không MITM sensitive traffic, không patch DRM/receipt. Có thể log process/console, firewall/DNS metadata, và UI state.

### 6.1 Ma trận chẩn đoán

| Lớp lỗi | Dấu hiệu quan sát hợp pháp | Loại trừ/cách xác nhận |
|---|---|---|
| Daemon local không chạy/crash | AppStore không mở, icon trắng, XPC 4097/connection invalidated trong log, process absent/respawn, kernel launch-constraint/AMFI messages | Inventory process trước/sau tap. Nếu network chưa tạo kết nối nào tới catalog thì không phải server reject. Trên picasso dùng CDC/SSH/ps nếu có; rootfs hiện không có `launchctl`, nên không giả định có công cụ Apple đầy đủ. |
| Network endpoint/DNS/TLS | Không có SYN/TLS tới `*.apps.apple.com`, `*.itunes.apple.com`, `*.mzstatic.com`; DNS fail; clock sai; TLS reset; captive portal | Chặn/cho phép endpoint theo firewall là negative control. Nếu stock iPhone cùng Wi-Fi hoạt động còn picasso không, nghiêng về local network/client fingerprint. Không dùng SSL inspection vì Apple nói services fail và việc này làm nhiễu chẩn đoán [8]. |
| Account session | Catalog vẫn mở nhưng sign-in loop/2FA fail; Get chuyển sang SignIn rồi quay lại; lỗi `akd`/AuthKit/ams account | Test cùng account trên stock iPhone và web. Nếu account tốt nhưng picasso không giữ session, nghi keychain/anisette/device trust. Không brute force/lặp đăng nhập nhiều lần vì rủi ro khóa account. |
| Server reject/commerce policy | TLS/HTTP thành công, UI nhận response nhưng purchase bị từ chối; lỗi billing/region/payment; server trả dialog nhất quán | So sánh free owned/free unowned/paid trên cùng account/network. Nếu catalog và auth tốt nhưng buyProduct fail lặp lại, nghi server trust/license/payment. Public traffic không giải được payload nếu không bypass pinning; vẫn phân loại được bằng timing và UI/log. |
| Install/LaunchServices | Download/progress xuất hiện rồi biến mất; placeholder treo; app không đăng ký icon; install log/mobileinstallation errors; `lsd` không thấy app | Nếu purchase/download đã hoàn tất nhưng bundle/icon absent, lỗi local install/LS. Drop/rebuild LS chỉ là thí nghiệm local hợp pháp nếu không sửa artifact Apple; phải ghi nhận thay đổi. |
| Code signing/AMFI | App cài xong nhưng exec bị kill; kernel/log AMFI/CoreTrust/signature errors; process không bao giờ hiện UI | Khác FairPlay: AMFI complain signature/trust/entitlement. Với `amfi_allow_any_signature=1`, lỗi này có thể bị che; không coi là production-equivalent. |
| FairPlay/license/decryption | Install xong nhưng launch bị SIGKILL; XNU log `set_code_unprotect()`/`missing FP keys` hoặc exit reason tương đương; `fairplayd` absent/exit-loop | Đây là nhánh DRM execution, không phải account session. Receipt invalid thường là app-level exit/error, khác kernel FairPlay kill. |
| Keybag/keychain/secure storage | sign-in không persist, token không lưu, securityd/keybagd errors, adapter rejects key operations | Trên picasso đây là nghi phạm local mạnh vì keybagd disabled và AKS adapter không implement key operations. |

### 6.2 Control experiments hợp pháp

- **Stock-device control:** cùng account, cùng Wi-Fi, một iPhone thật nếu có. Nếu stock thành công/picasso fail, loại trừ account và upstream outage.
- **Network negative controls:** chặn telemetry/ads riêng (`xp.apple.com`, `ca.iadsdk.apple.com`) — theo Leith core vẫn nên hoạt động [14]. Sau đó chặn catalog/assets để xác nhận dependency.
- **Account control:** dùng account test của chính user, đã có sẵn ít nhất một free app trong purchase history. Không tạo/giả identity.
- **Time control:** sync thời gian hợp lệ; TLS/cert validation rất nhạy clock.
- **One-variable-at-a-time:** không đổi boot args/daemon policy trong cùng một lần với đổi network/account.

---

## 7. Ý nghĩa cụ thể cho picasso

### 7.1 Blocker xếp theo xác suất/ảnh hưởng

1. **Secure Enclave/activation/BAA manufacturing chain — hard blocker tiềm năng cao nhất.**  
   FACT: Apple attestation server từ chối cấp attestation nếu không nhận ra genuine Apple hardware [11]. FACT: activation/anisette/FairPlay commerce state gắn với UDID, Secure Enclave keys và FairPlay key data [13]. FACT: `afds` trong purchase còn chứa blob do NFC secure element tạo [13]. FACT(repo): `nfcd`/`nfrestore` đang bị disable. Picasso không có Apple SEP/SIK/UCRT thật và cũng không có Apple NFC secure element.

2. **Keybag/keychain/secure storage chưa implement.**  
   FACT(repo): keybagd disabled, Data unprotected, AKS adapter reject keybag/key operations. INFERENCE: account tokens, license state, FairPlay state hoặc protected secrets có thể không persist/đúng semantic. Exact dependency hiện là UNKNOWN nhưng class inventory có `KeybagRequestOperation`/`KeybagSyncOperation` trong store stack [17].

3. **Device identity incoherent.**  
   FACT(repo): iPhone10,3 userland + Qualcomm ADT chip id + Darwin23 donor. INFERENCE: server-visible fingerprint không nhất quán; không có patch userland “legitimate” nào biến nó thành genuine iPhone X.

4. **FairPlay daemon/runtime chưa chứng minh.**  
   FACT(repo): fairplayd từng exit-loop. FACT(XNU): thiếu FP keys sẽ kill encrypted app. FACT(Leith): ngay cả `adid`/anisette cũng gọi FairPlayIOKit khi khởi động [13]. INFERENCE: cho tới khi có test anisette và encrypted App Store app launch thành công, FairPlay là blocker độc lập với cả commerce lẫn runtime.

5. **Networking/TLS/time/APNs.**  
   FACT(repo): Wi-Fi bring-up còn riêng các regression; không có Apple cellular baseband. INFERENCE: storefront cần TCP/TLS/DNS/time ổn trước; APNs có thể fail vì activation/push certificate, nhưng không nên nhầm đây là lý do storefront anonymous fail nếu catalog TLS chưa sạch.

6. **Local LaunchServices/install pipeline.**  
   FACT(repo): lsd từng cần rebuild cho system content. INFERENCE: ngay cả nếu license/download thành công, icon/app launch vẫn có thể fail vì LS/installd/container pipeline.

7. **mobileasset/softwareupdate disabled.**  
   FACT(repo). Đây không phải blocker storefront ban đầu, nhưng có thể ảnh hưởng asset/OTA phụ hoặc thí nghiệm system content. Không trộn với app updates.

### 7.2 Những gì có thể đạt thực tế

- **Milestone hợp lý đầu tiên:** mở storefront/search/xem app page. Đây là bậc ít phụ thuộc account/payment/FairPlay nhất.
- **Milestone thứ hai:** account sign-in/persist session. Nếu fail, không nên kết luận App Store commerce impossible; cần tách AuthKit/keychain/anisette/activation.
- **Milestone thứ ba:** acquisition một app free nhỏ bằng account thật của user. Đây mới là test commerce/license đầu tiên.
- **Milestone thứ tư:** launch app đó. Tách rõ install success và FairPlay execution.
- **Không nên kỳ vọng:** paid purchase/IAP/OS update/Apple Pay là milestone gần.

---

## 8. Checklist thí nghiệm an toàn theo bậc

> Nguyên tắc: một biến mỗi lần; không flash; không patch DRM/receipt/entitlement; không thu thập credential; không lặp sign-in gây khóa account. Ghi lại image/manifest, boot args, timestamp, network, và process state.

### Tier 0 — chuẩn bị quan sát

- [ ] Ghi nhận exact boot image + manifest + boot args + Data generation.
- [ ] Xác nhận Wi-Fi có IP, DNS, gateway, thời gian đúng.
- [ ] Inventory process: `AppStore`, `appstored`, `itunesstored`, `amsaccountsd`, `amsengagementd`, `storekitd` nếu có, `installd`, `installcoordinationd`, `lsd`, `amfid`, `fairplayd*`, `adid`, `akd`, `mobileactivationd`, `apsd`, `securityd`, `keybagd`.
- [ ] Ghi process nào absent/disabled theo policy. Không bật hàng loạt chỉ để “xem có may mắn không”.

### Tier 1 — anonymous storefront

- [ ] Mở App Store từ SpringBoard; chụp UI bằng `scripts/picasso-ui.py` nếu phù hợp.
- [ ] Search một app free phổ biến, mở product page.
- [ ] Ghi network metadata ở firewall/router hoặc host gateway: DNS/TCP/TLS host, không inspect payload TLS.
- [ ] Negative control: chặn `xp.apple.com`/`ca.iadsdk.apple.com`; theo nghiên cứu [14] core vẫn nên hoạt động. Nếu storefront fail chỉ vì analytics bị chặn, đó là anomaly local cần ghi, không phải expected dependency.
- [ ] Nếu fail trước cả network catalog: phân loại local daemon/UI/rendering, không phải server reject.

### Tier 2 — account session, không mua gì

- [ ] Đăng nhập account thật của user một lần; không lưu password vào repo/log.
- [ ] Quan sát có qua được credential/2FA/terms/payment prompt không.
- [ ] Reboot RAM-boot lại cùng persistent Data nếu được và kiểm tra session persist.
- [ ] Phân loại fail: credentials/2FA, keychain persist, anisette/device trust, hay server policy.
- [ ] Nếu fail lặp lại cùng một điểm, dừng; không brute force.

### Tier 3 — acquisition free app

- [ ] Chọn một free app nhỏ, còn hỗ trợ iOS 16/arm64, chưa từng thuộc account.
- [ ] Tap Get một lần; ghi các trạng thái: sign-in required, payment prompt, server dialog, progress ring, placeholder, install completion.
- [ ] Nếu fail sau Get nhưng catalog/search vẫn tốt: ưu tiên nghi commerce/device trust/license, không đổi network.
- [ ] Nếu download progress hoàn tất nhưng icon không xuất hiện: chuyển nhánh install/LS/container.
- [ ] Không cố sửa SINF/receipt/entitlement hoặc dump/tháo DRM.

### Tier 4 — launch và phân tách DRM/codesign/receipt

- [ ] Launch app free vừa install.
- [ ] Nếu kill ngay: lấy kernel/exit evidence. Phân biệt AMFI signature errors vs `set_code_unprotect`/FairPlay missing keys vs app receipt validation.
- [ ] Test offline sau khi đã install: nếu app chạy offline, không có nghĩa receipt không tồn tại; chỉ nghĩa runtime không cần server mỗi lần launch.
- [ ] Không bypass FairPlay. Nếu fail vì missing keys, đó là kết quả nghiên cứu hợp lệ.

### Tier 5 — redownload và update

- [ ] Dùng account đã sở hữu một free app khác; xóa/reinstall nếu hợp pháp và an toàn, hoặc chọn app chưa cài nhưng đã trong purchase history.
- [ ] So sánh acquisition mới vs redownload owned.
- [ ] Test update một app đã install nếu có update nhỏ; phân biệt update server metadata vs local install.

### Tier 6 — paid/IAP (chỉ khi user chủ động chấp nhận)

- [ ] Không mua chỉ để “thử”. Nếu user đã có paid app/IAP hợp lệ, ưu tiên dùng purchase history hiện có.
- [ ] Nếu test IAP, dùng app/account của chính user và số tiền nhỏ nhất có thể; ghi rõ payment region.
- [ ] Không cố restore/replay transaction hoặc modify receipt.

### Tier 7 — controls

- [ ] Cùng account trên stock iPhone + cùng Wi-Fi nếu có.
- [ ] Picasso trên network khác (không bắt buộc) để loại trừ DNS/proxy/captive portal.
- [ ] Time skew intentionally incorrect trong một test riêng rồi revert: chứng minh TLS/cert sensitivity, sau đó không dùng làm baseline.

---

## 9. Câu hỏi còn mở

1. **UNKNOWN:** trên exact iOS 16.7.16/20H392, interface và phân chia nhiệm vụ hiện tại giữa `appstored`, `itunesstored`, `storekitd` là gì? Class-dump 12.4 chỉ là baseline lịch sử.
2. **UNKNOWN:** `afds`/BAA/NFC-secure-element blob trong `buyProduct` là mandatory cho mọi free/paid download, hay chỉ conditional risk/payment/device flow?
3. **UNKNOWN:** picasso hiện có daemon binary/label nào trong rootfs 20H392 thật (`fairplayd.A2` vs `fairplayd.H2`, `storekitd` path, `adid` path) và launchd state mặc định ra sao?
4. **UNKNOWN:** mobileactivationd trên picasso có thể hoàn thành bất kỳ activation exchange hợp lệ nào không, hay fail ngay vì Secure Enclave/FairPlay certificate/manufacturing identity?
5. **UNKNOWN:** account token/AMS/FairPlay state phụ thuộc bao nhiêu vào keybagd/keychain protected storage trong iOS 16; mức nào chỉ cần unprotected file, mức nào bắt buộc keybag.
6. **UNKNOWN:** server có hard-check Darwin version/hwp/chip/product consistency cho catalog hay chỉ cho purchase/attestation?
7. **UNKNOWN:** FairPlay runtime trên picasso fail ở license acquisition, fairplayd startup, FairPlayIOKit interface, hay kernel page-in — cần một encrypted-app test hợp pháp để tách.

---

## 10. Nguồn

### Apple chính thức

1. Apple Platform Security, “App code signing process in iOS, iPadOS, tvOS, visionOS, and watchOS” — mandatory code signing, Apple-issued certificates:  
   https://support.apple.com/guide/security/app-code-signing-process-sec7c917bf14/web
2. Apple Platform Security, “Intro to app security for iOS, iPadOS, and visionOS” — centralized distribution/review/runtime checks:  
   https://support.apple.com/guide/security/intro-app-security-ios-ipados-visionos-secf49cad4db/web
3. Apple Developer, “Validating receipts on the device” — PKCS#7/ASN.1 receipt, Apple chain, bundle/version/device hash:  
   https://developer.apple.com/documentation/appstorereceipts/validating-receipts-on-the-device.md
4. Apple Developer, “Validating receipts with the App Store” — production receipt presence, `verifyReceipt` deprecated, server-side validation warning:  
   https://developer.apple.com/documentation/storekit/validating-receipts-with-the-app-store.md
5. Apple Developer, `AppTransaction` — iOS 16+, App Store-signed app download transaction, device verification/refresh:  
   https://developer.apple.com/documentation/storekit/apptransaction.md
6. Apple Developer, `Transaction` — iOS 15+, signed JWS IAP transactions/current entitlements/device verification:  
   https://developer.apple.com/documentation/storekit/transaction.md
7. Apple Developer, App Store Server API — server-side transaction/subscription API independent of app installation state:  
   https://developer.apple.com/documentation/appstoreserverapi.md
8. Apple Support, “Use Apple products on enterprise networks” — activation/attestation hosts, App Store hosts, SSL inspection failure, APNs:  
   https://support.apple.com/en-us/101555
9. Apple iPad User Guide, “Get apps in the App Store on iPad” — internet + Apple Account, free/paid purchase flow, biometric/passcode/password:  
   https://support.apple.com/guide/ipad/get-apps-ipad9b4cea76/ipados
10. Apple Support payment/region docs — payment method requirements, free-app edge cases, region mismatch/unpaid orders:  
   https://support.apple.com/en-us/111741  
   https://support.apple.com/en-us/118429  
   https://support.apple.com/en-us/108095  
   https://support.apple.com/en-us/118283
11. Apple Platform Security, “Attestation process security” — UIK/UCRT/SIK, manufacturing record, genuine-hardware gate:  
   https://support.apple.com/guide/security/attestation-process-security-sec97eb9e2f2/web
12. Apple Platform Security, “Secure software updates” — OS update trust boundary separate from apps:  
   https://support.apple.com/guide/security/secure-software-updates-sec8f7c2042d/web

### Nghiên cứu đo/reverse engineering public

13. D.J. Leith, “Device And User Identifiers In iPhone Network Traffic: Activation, Attestation And Anisette”, 2026 — iPhone 8 iOS 16.7.11; activation, BAA, GrandSlam/App Store anisette, UDID binding, FairPlay/afds evidence:  
   https://www.scss.tcd.ie/Doug.Leith/pubs/iphone_identifiers.pdf
14. D.J. Leith, “Poor Privacy Practices Of The Apple App Store”, arXiv:2610.05475, 2026 — App Store endpoints/tokens, login requirement, blocking telemetry/ads still allows view/search/install/open:  
   https://arxiv.org/abs/2610.05475  
   data repo: https://github.com/doug-leith/poor-privacy-practices-of-the-apple-app-store
15. Shindan/RandoriSec process database — paths/users of `appstored`, `itunesstored`, `amsaccountsd`, `amsengagementd`, `fairplayd.H2`, `amfid`, `apsd`, `mobileactivationd`, `mobileassetd`:  
   https://kb.shindan.io/kb/ios/processes/daemons/appstored/  
   https://kb.shindan.io/kb/ios/processes/daemons/itunesstored/  
   https://kb.shindan.io/kb/ios/processes/daemons/fairplayd.h2/
16. xybp888/iOS-Header, `appstored` XPCServiceClient (iOS 12.4) — service split purchase/update/personalization/history/library/IAP/diagnostic/crossfire:  
   https://github.com/xybp888/iOS-Header/blob/master/12.4/PrivateFrameworks/AppStoreDaemon.framework/Support/appstored/XPCServiceClient.h
17. xybp888/iOS-Header directories (iOS 12.4) — AppStoreDaemon/iTunesStore/AppleMediaServices class inventory; useful as historical inference only:  
   https://github.com/xybp888/iOS-Header/tree/master/12.4/PrivateFrameworks/AppStoreDaemon.framework/Support/appstored  
   https://github.com/xybp888/iOS-Header/tree/master/12.4/PrivateFrameworks/iTunesStore.framework/Support/itunesstored  
   https://github.com/xybp888/iOS-Header/tree/master/12.4/PrivateFrameworks/AppleMediaServices.framework
18. apple-oss-distributions/xnu, `bsd/kern/mach_loader.c` — encrypted Mach-O handling and `EXEC_EXIT_REASON_FAIRPLAY_DECRYPT`:  
   https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/mach_loader.c
19. Shindan sysdiagnose/process material and installation-related paths; plus public overview of installation pipeline:  
   https://kb.shindan.io/kb/ios/processes/daemons/installcoordinationd/  
   https://insidebinary.com/blog/how-ios-installs-apps-from-download-to-home-screen
20. “Intercepting the App Store's Traffic on iOS” (2013) — old but direct evidence of UI `AppStore` vs sensitive daemon `itunesstored` split and TLS validation; version-specific, not proof of iOS 16 behavior:  
   https://blog.adqt.fr/blog/2013/08/20/intercepting-the-app-stores-traffic-on-ios/
21. RevenueCat known StoreKit daemon issue — evidence of `com.apple.storekitd` XPC role in modern iOS; iOS 18-specific bug, used only for daemon role:  
   https://www.revenuecat.com/docs/known-store-issues/storekit/ios-18-purchase-fails-due-to-failed-storekitdaemon-connection
22. OWASP MASTG iOS platform/install/code-signing material — high-level installation and FairPlay background; secondary source:  
   https://mas.owasp.org/MASTG/0x06a-Platform-Overview/  
   https://mas.owasp.org/MASTG/techniques/ios/MASTG-TECH-0056/
23. qyang-nj/llios `LC_ENCRYPTION_INFO` note — public Mach-O encryption fields and App Store `cryptid` observation:  
   https://github.com/qyang-nj/llios/blob/main/macho_parser/docs/LC_ENCRYPTION_INFO.md
24. Fugu15/OBTS slides — AMFI/CoreTrust/amfid flow; exploit details intentionally not used here:  
   https://objectivebythesea.org/v5/talks/OBTS_v5_lHenze.pdf
25. blacktop/ipsw-diffs — continuity of `/System/Library/PrivateFrameworks/AppStoreDaemon.framework/Support/appstored` across modern iOS versions:  
   https://github.com/blacktop/ipsw-diffs/
26. Eclectic Light, “Inside the App Store: how it delivers your apps” — macOS 11 unified-log view of App Store/AppleMediaServices/appstored purchase sequence, useful as cross-platform analogy only:  
   https://eclecticlight.co/2021/05/05/inside-the-app-store-how-it-delivers-your-apps/
27. Dortania OpenCore iServices guide — Hackintosh prior art that Apple services are sensitive to coherent device identity/network interface/account trust; **not** evidence that iOS-on-non-Apple can satisfy SEP-backed activation/attestation:  
   https://dortania.github.io/OpenCore-Post-Install/universal/iservices.html

### Repo evidence

28. `board.toml` — pinned iPhone10,3 16.7.16/20H392 userland, iPadOS 17.7.11 kernel donor, launch job disable list, boot args, ADT identity.
29. `docs/persistent-data-20g.md` — unencrypted development Data, no keybags/passcodes/secure erasure.
30. `docs/keystore-state-investigation.md` — unprotected state-only AppleKeyStore adapter; keybag/key operations unsupported.
31. `drivers/NativeMobileDisplay/boot-progress/BootWatchdogPolicy.c` — historical fairplayd exit-loop observation.
32. `package/picasso-springboard/picasso-springboard-probe.m` — LaunchServices rebuild behavior and `/private/var/installd/Library/Caches` candidate evidence.

---

## Kết luận thực dụng

Picasso nên theo lộ trình “measure first, commerce later”: chứng minh storefront/search trước, rồi account session, rồi một acquisition free, rồi launch. Không nên đầu tư vào paid purchase/IAP hay OS update trước khi có bằng chứng activation/anisette/keybag/FairPlay tối thiểu. Nếu storefront hoạt động nhưng `buyProduct` fail ngay sau account sign-in, giả thuyết mạnh nhất là server-side device trust/attestation/activation chứ không phải UI hay networking. Nếu app install được nhưng launch bị kill với FairPlay/missing-key evidence, đó là blocker runtime độc lập và không thể giải quyết hợp pháp bằng patch receipt/entitlement.
