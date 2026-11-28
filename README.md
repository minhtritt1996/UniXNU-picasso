# UniXNU-picasso (Redmi K30 5G / SM7250)

Dự án thử nghiệm chạy nhân **UniXNU** và userspace **iOS 16.7.16 (20H392)** trên điện thoại **Xiaomi Redmi K30 5G (`picasso` / Qualcomm SM7250)** thông qua **RAM-boot (`fastboot boot`)**.

Dự án được xây dựng bằng cách **tham khảo nhiều repository mã nguồn mở trên GitHub** và sử dụng **AI Agent** để tổng hợp, đối chiếu kiến trúc, port driver, debug và kiểm chứng trực tiếp trên máy thật.

---

## Đã hoạt động (đã kiểm chứng trên máy thật)

- **Boot & Lưu trữ:** UEFI boot lên UniXNU, UFS (`NativeUfs`), mount APFS và phân vùng persistent `/private/var`.
- **CPU:** 8 nhân SMP hoạt động cùng CPUFreq scaling (`ArmCpu`, `NativeCpuFreq`).
- **Màn hình, Cảm ứng & Điều khiển:** Màn hình 120 Hz scanout ổn định, điều chỉnh độ sáng WLED vật lý (`PicassoBrightness`), cảm ứng Novatek (`g7a_36_02_0c`), phím bấm vật lý.
- **GPU:** Adreno 620 & Metal (`sheng-gpu-metal=1`), đã xử lý ngắt hoàn tất GPU (GPU completion interrupt) và IOSurface fast-create.
- **Pin & Sạc:** Đọc phần trăm pin và trạng thái sạc USB (`PicassoBattery` / `PicassoPower`).
- **Wi-Fi (WCN3990 / `ath10k` / `libRaphaelWifi`):** Hỗ trợ 2.4 GHz và 5 GHz (WPA2), QRTR/RMTFS RAM-only, có kết nối mạng và chạy SSH (`dropbear`).
- **Bluetooth (WCN3990):** Nạp firmware và chạy HCI UART DMA, `bluetoothd` hoạt động, hiển thị mục **Bluetooth: On** trong Settings, nút Bluetooth sáng xanh trong Control Center và đã quét thấy thiết bị thật qua sóng.
- **Âm thanh (mức driver):** Đã thông đường phát loa (TFA9874) và thu micro qua ADSP / GLINK / APR bằng công cụ kiểm tra trực tiếp.
- **USB CDC Console (`1209:0001`):** Ghi log kernel trực tiếp, chụp màn hình (`shot`), gửi thao tác chạm/vuốt (`tap`/`swipe`) và `reboot-fastboot`.

---

## Chưa làm / Còn hạn chế

- **Mạng di động (Cellular):** Chưa làm SIM, Baseband dữ liệu di động, nghe gọi và SMS.
- **Camera & Đèn flash:** Chưa làm.
- **Cảm biến & Định vị:** Chưa làm cảm biến (gia tốc kế, con quay hồi chuyển, tiệm cận, ánh sáng, la bàn) và GPS.
- **Sinh trắc học & Bảo mật phần cứng:** Chưa làm cảm biến vân tay / Biometrics / SEP đầy đủ.
- **Apple iServices:** Chưa làm Apple ID, iCloud, App Store, iMessage và FaceTime (mới có ghi chú nghiên cứu tại `docs/research/`).
- **Âm thanh người dùng cuối:** Chưa hoàn thiện phát/thu qua hệ thống `mediaserverd` / AudioQueue và chưa kiểm chứng âm thanh phát ra thực tế bằng tai nghe/nghe trực tiếp.
- **Bluetooth nâng cao & CLI qua SSH:** Chưa kiểm chứng ghép đôi / truyền phát âm thanh Bluetooth A2DP/HFP hoàn chỉnh; các tool CLI chạy qua `dropbear` (`pid=2`) hiện có `TASK_BOOTSTRAP_PORT = 0` nên chưa gọi trực tiếp dịch vụ XPC của `bluetoothd`.
- **USB dữ liệu chuẩn:** Chưa làm MTP / `usbmuxd` / đồng bộ dữ liệu qua USB.
- **Nguồn & Sleep:** Chưa tối ưu chế độ ngủ sâu (deep sleep) và thời lượng pin.

---

## Lưu ý an toàn

- **Chỉ RAM-boot (`fastboot boot <image>.img`)**, tuyệt đối **không** dùng `fastboot flash` để tránh làm hỏng phân vùng máy.

---

## Tham khảo

- UniXNU: https://github.com/UniXNU/UniXNU
- UniXNU-picasso: https://github.com/YinCQL/UniXNU-picasso
- uefi_picasso: https://github.com/YinCQL/uefi_picasso
