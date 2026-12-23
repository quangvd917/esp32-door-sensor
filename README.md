# Cảm biến cửa chạy pin – ESP32-C3 + ESP32-S3

Cửa mở thì điện thoại nhận tin nhắn Telegram. Lúc chờ, cảm biến **bị ngắt nguồn hoàn toàn**, chỉ còn khoảng 3 µA
qua các điện trở kéo.

*Battery door sensor: an ESP32-C3 node that powers itself off between events (hardware latch) and reports over
ESP-NOW to an ESP32-S3 gateway, which forwards to Telegram and Home Assistant (MQTT). Docs and UI are in Vietnamese.*

```
cửa đóng/mở → node ESP32-C3 (pin) ──ESP-NOW──> gateway ESP32-S3 (cắm điện) ──WiFi──> Telegram / Home Assistant
```

| Thư mục | Nội dung |
|---|---|
| `node/` | firmware cảm biến, ESP32-C3 Super Mini |
| `gateway/` | firmware gateway, ESP32-S3 DevKitC |
| `common/` | gói tin ESP-NOW và địa chỉ MAC dùng chung |
| `docs/` | hướng dẫn cho người dùng cuối (PDF) |

## Nạp code

Cần [PlatformIO](https://platformio.org/).

1. Sửa 3 byte cuối trong `common/gateway_mac.h` thành số của riêng bạn. Node và gateway phải build với **cùng** file này.
2. Nạp gateway: `pio run -d gateway -t upload`
3. Nạp từng node: `pio run -d node -t upload`

> ⚠️ **Ngắt pin trước khi cắm USB vào node.** Với mạch bên dưới, 3.3 V từ USB chạy ngược qua Q1 vào pin.

## Cài đặt gateway

Không cần sửa code. Cấp điện cho gateway, dùng điện thoại vào WiFi **`DoorGateway`** (mật khẩu `cambiencua`), trang cài đặt
sẽ hiện ra (hoặc mở http://192.168.4.1). Nhập WiFi nhà (2.4 GHz), token của bot Telegram (tạo ở @BotFather) và tên cửa.
Nhắn cho bot một câu bất kỳ để nó biết gửi cho ai.

Sau đó xem trạng thái cửa, pin và lịch sử ở http://door-gateway.local, hoặc JSON ở `/api/state`.

**Home Assistant:** copy `gateway/include/config.example.h` thành `user_config.h`, điền `MQTT_HOST`, user và mật khẩu rồi nạp lại.
Thiết bị tự hiện qua MQTT discovery. `user_config.h` đã nằm trong `.gitignore`.

Đèn RGB: tắt = bình thường, chớp xanh lá = vừa nhận tín hiệu, đỏ mờ = mất mạng hơn 15 giây.

## Mạch của node

Firmware này cần mạch tự ngắt nguồn: **GPIO3 = HOLD, GPIO0 = cửa, GPIO4 = đo pin.**

```
BAT+ ──┬───────────── S [Q1 AO3401A] D ──┬── chân 3V3 của ESP32-C3
       │                    G            ├── 470µF + 100nF → GND
       │                    │            └── 1M ─┬─ 1M → GND
       ├── 1M ──────────────┤ (nút G)            └→ GPIO4, 100nF → GND
       │                    ├──|<── D1 1N4148W (cathode ở P1) ── P1
       │                    ├──|<── D2 1N4148W (cathode ở P2) ── P2
       │                    └── D [Q2 AO3400A] S ── GND
       │                          G ── 100k ── GPIO3 (HOLD)
       │                          G ── 1M ── GND
       ├── 1M ── P1 ── 1µF ── DOOR
       ├── 1M ── P2 ── 1µF ── DOOR_N
       ├── 1M ── DOOR ── [công tắc từ MC-38] ── GND
       │         DOOR ── 1M ── GPIO0
       │         DOOR ── G [Q3 AO3400A]
       └── 1M ── DOOR_N ── D [Q3] S ── GND
```

Cửa đổi trạng thái → C1 hoặc C2 tạo xung kéo G xuống → Q1 mở → ESP32 có điện và bật HOLD để tự giữ nguồn → gửi tin → nhả HOLD → tắt.

- Pin **LiFePO4 14500 (3.2 V)** cấp thẳng vào chân 3V3. **Không dùng pin Li-ion 3.7 V** (đầy là 4.2 V, quá mức chịu của ESP32).
- Chỉ sạc bằng bộ sạc LiFePO4 3.6 V.

## Những điều đã đo được

- Super Mini phải đặt công suất phát **8.5 dBm**. Ở mức mặc định, gói ESP-NOW không tới được gateway.
- Khi vừa mở cửa, `digitalRead` đọc nhầm thành "đóng" khoảng 250 ms, nên node đọc cửa bằng ADC.
- Phải chờ 400 ms sau khi có điện mới đo pin (cầu chia 1M/1M + 100 nF nạp chậm), đo sớm sẽ báo pin yếu nhầm.
- Hai board ở gần thì ESP-NOW vẫn nhận được dù lệch kênh, nên gateway gửi lại kênh thật để node tự sửa.
- Xung kích tự giữ nguồn khoảng 560 ms, ngắn nhất 236 ms khi đóng mở nhanh.

## Giới hạn

- **Không thay được hệ thống chống trộm.** Gói ESP-NOW không mã hoá, không xác thực: người ở gần có thể giả tín hiệu.
- Trang web của gateway không có mật khẩu: ai vào được WiFi nhà đều xem và sửa cài đặt được.
- Kết nối tới Telegram chưa kiểm tra chứng chỉ TLS (`setInsecure`).
- Đóng mở lại trong khoảng 1–2 giây có thể bị sót. Tối đa 8 node.

## Giấy phép

[MIT](LICENSE)
