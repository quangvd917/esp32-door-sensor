// Node cảm biến cửa – ESP32-C3 Super Mini trên mạch tự ngắt nguồn (power latch).
//
// Mỗi lần cửa đổi trạng thái, xung kích mở Q1 → chip có điện → chạy setup():
//   1. Bật HOLD ngay lập tức để tự giữ nguồn.
//   2. Đo pin lúc nghỉ, đọc cửa (chờ ổn định: khi mở cửa, DOOR lên từ từ).
//   3. Gửi ESP-NOW tới gateway, chờ ack, thử lại; mất kênh thì quét lại 1..13.
//   4. Theo dõi cửa; đổi thì gửi tiếp. Cửa đứng yên STABLE_MS mới nhả HOLD
//      (để tụ C1/C2 hồi phục, lần đổi sau chắc chắn kích được).
//   5. Nhả HOLD → mất nguồn. Nếu còn sống (xung chưa tắt / đang cắm USB) thì
//      tiếp tục theo dõi như bước 4.
//
// Chân theo PCB: HOLD=GPIO3, DOOR_SENSE=GPIO0, VBAT_ADC=GPIO4, LED xanh=GPIO8.

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "../../common/door_proto.h"
#include "../../common/gateway_mac.h"

constexpr int PIN_HOLD  = 3;
constexpr int PIN_SENSE = 0;
constexpr int PIN_VADC  = 4;

constexpr uint32_t STABLE_MS     = 1500;   // cửa đứng yên bao lâu thì nhả nguồn
constexpr uint32_t MAX_ON_MS     = 20000;  // giới hạn thời gian chạy (reed bị rung liên tục)
// Cầu chia R9/R10 (1M/1M) + C5 100 nF nạp với tau đo được 60 ms. Đo lúc ~150 ms chỉ đạt ~92%
// (pin 3.30 V đọc ra 3.03 V → báo pin yếu nhầm); 400 ms thì đạt 99.9%.
constexpr uint32_t VBAT_SETTLE_MS = 400;
constexpr uint16_t LOW_BATT_MV   = 3050;   // LiFePO4: dưới ~3.0 V là gần cạn
constexpr uint32_t ACK_TIMEOUT   = 60;     // ms chờ callback gửi
constexpr int      SEND_TRIES    = 3;

static const uint8_t GW[6] = {GATEWAY_MAC};

static Preferences prefs;
static uint8_t  channel = 1;
static uint32_t seq = 0;
static uint16_t vbat_mv = 0;
static uint8_t  extra_flags = 0;
static volatile int tx_state = 0;  // 0 đang chờ, 1 ok, -1 lỗi
static volatile uint8_t gw_channel = 0;   // kênh gateway báo về (0 = chưa nhận)
static volatile uint32_t gw_seq = 0;

#define LOG(...) Serial.printf(__VA_ARGS__)

static bool set_channel(uint8_t ch);

// Có máy tính cắm USB không? Host gửi gói SOF mỗi 1 ms → bộ đếm frame của USB-Serial-JTAG tăng.
// Bản PCB v2 có Q4 chặn dòng ngược: khi đang cắm USB thì không giữ nguồn pin (HOLD = LOW)
// để 3.3 V từ USB không nạp ngược vào pin. Sạc USB "câm" (không có host) thì không phát hiện được.
#include "soc/usb_serial_jtag_reg.h"
static uint32_t usb_frame() {
  return REG_GET_FIELD(USB_SERIAL_JTAG_FRAM_NUM_REG, USB_SERIAL_JTAG_SOF_FRAME_INDEX);
}
static bool usb_host_present() {
  static uint32_t last_ms = 0, last_frame = 0;
  static bool present = false;
  uint32_t now = millis();
  if (now - last_ms >= 5) {
    uint32_t f = usb_frame();
    present = (f != last_frame);
    last_frame = f;
    last_ms = now;
  }
  return present;
}

static void on_sent(const uint8_t *, esp_now_send_status_t s) {
  tx_state = (s == ESP_NOW_SEND_SUCCESS) ? 1 : -1;
}

static void on_recv(const uint8_t *mac, const uint8_t *data, int len) {
  if (len != sizeof(DoorReply) || memcmp(mac, GW, 6)) return;
  const DoorReply *r = (const DoorReply *)data;
  if (r->magic != DOOR_PROTO_MAGIC) return;
  gw_seq = r->seq;
  gw_channel = r->channel;
}

// Chờ gateway trả lời kênh; nếu khác kênh đang dùng thì chuyển và lưu lại
static void check_reply(uint32_t s) {
  uint32_t t = millis();
  while (gw_seq != s && millis() - t < 30) delay(1);
  if (gw_seq != s) return;  // không có trả lời (gateway bản cũ?) – giữ nguyên
  uint8_t ch = gw_channel;
  if (ch >= 1 && ch <= 13 && ch != channel) {
    LOG("[%5lu] gateway o kenh %u (dang dung %u) -> doi kenh\n", millis(), ch, channel);
    channel = ch;
    set_channel(ch);
    prefs.putUChar("ch", ch);
  }
}

static uint16_t read_vbat_mv() {
  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) sum += analogReadMilliVolts(PIN_VADC);
  return sum / 16 * 2;  // cầu chia 1M/1M
}

// Đọc cửa bằng ADC thay vì mức logic: khi chip vừa có điện, DOOR (cửa mở) mới ở ~1.6 V
// và lên 3.3 V rất chậm (qua R6 + C1) nên digitalRead đọc nhầm "đóng" ~250 ms đầu.
// Cửa đóng thì reed kéo DOOR về 0 V ngay → ngưỡng 600 mV phân biệt được tức thì.
constexpr uint32_t DOOR_OPEN_MV = 600;
static int read_door() { return analogReadMilliVolts(PIN_SENSE) > DOOR_OPEN_MV; }

// Cần 3 lần đọc liên tiếp giống nhau, cách nhau 5 ms (chống dội reed)
static int read_door_stable() {
  int v = read_door(), same = 1;
  while (same < 3) {
    delay(5);
    int n = read_door();
    if (n == v) same++; else { v = n; same = 1; }
  }
  return v;
}

static bool set_channel(uint8_t ch) {
  esp_now_del_peer(GW);
  // Đổi kênh khi STA chưa kết nối AP: bật promiscuous tạm thời thì radio mới thực sự chuyển kênh
  esp_wifi_set_promiscuous(true);
  esp_err_t e = esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);
  uint8_t cur; wifi_second_chan_t sc;
  esp_wifi_get_channel(&cur, &sc);
  if (e != ESP_OK || cur != ch) { LOG("  set kenh %u -> dang o %u (%s)\n", ch, cur, esp_err_to_name(e)); return false; }
  esp_now_peer_info_t p{};
  memcpy(p.peer_addr, GW, 6);
  p.channel = ch;
  return esp_now_add_peer(&p) == ESP_OK;
}

static bool send_raw(const DoorPacket &pk, int tries) {
  for (int i = 0; i < tries; i++) {
    tx_state = 0;
    esp_err_t e = esp_now_send(GW, (const uint8_t *)&pk, sizeof pk);
    if (e != ESP_OK) { LOG("  esp_now_send loi %s\n", esp_err_to_name(e)); delay(5); continue; }
    uint32_t t = millis();
    while (tx_state == 0 && millis() - t < ACK_TIMEOUT) delay(1);
    if (tx_state == 1) return true;
    LOG("  kenh %u lan %d: %s\n", pk.channel, i, tx_state ? "khong ack" : "timeout");
    delay(5 + i * 10);
  }
  return false;
}

// Gửi một sự kiện; nếu kênh đã lưu không còn đúng thì quét 1..13 và lưu kênh mới
static bool send_event(DoorEvent ev, int door) {
  DoorPacket pk{DOOR_PROTO_MAGIC, DOOR_PROTO_VERSION, (uint8_t)ev, (uint8_t)door,
                vbat_mv, 0, channel, ++seq};
  pk.flags = extra_flags | (vbat_mv < LOW_BATT_MV ? FL_LOW_BATT : 0);
  prefs.putUInt("seq", seq);

  if (send_raw(pk, SEND_TRIES)) {
    LOG("[%5lu] gui %s cua=%s seq=%lu kenh %u: OK\n", millis(), ev ? "CHANGE" : "WAKE",
        door ? "MO" : "DONG", (unsigned long)seq, channel);
    check_reply(seq);
    return true;
  }
  LOG("[%5lu] kenh %u khong ack, quet lai...\n", millis(), channel);
  extra_flags |= FL_RESCAN;
  for (uint8_t ch = 1; ch <= 13; ch++) {
    if (ch == channel) continue;
    if (!set_channel(ch)) { LOG("  set kenh %u loi\n", ch); continue; }
    pk.channel = ch;
    pk.flags |= FL_RESCAN;
    if (send_raw(pk, 1)) {
      channel = ch;
      prefs.putUChar("ch", ch);
      LOG("[%5lu] tim thay gateway o kenh %u\n", millis(), ch);
      check_reply(seq);
      return true;
    }
  }
  set_channel(channel);  // không tìm thấy: giữ kênh cũ cho lần sau
  LOG("[%5lu] KHONG gui duoc (gateway tat?)\n", millis());
  return false;
}

void setup() {
  // 1. Tự giữ nguồn – phải là việc đầu tiên
  pinMode(PIN_HOLD, OUTPUT);
  digitalWrite(PIN_HOLD, HIGH);

  pinMode(PIN_SENSE, INPUT);
  analogSetPinAttenuation(PIN_VADC, ADC_11db);
  Serial.setTxTimeoutMs(0);  // chạy pin không có USB host: không được treo
  Serial.begin(115200);

  // 2. Đọc cửa ngay (trạng thái đã kích node dậy), rồi chờ mạch đo pin nạp xong mới đo pin.
  //    Vẫn đo trước khi bật WiFi để không dính sụt áp do dòng phát.
  analogSetPinAttenuation(PIN_SENSE, ADC_11db);
  int door = read_door_stable();

  prefs.begin("door", false);
  channel = prefs.getUChar("ch", 1);
  seq = prefs.getUInt("seq", 0);

  while (millis() < VBAT_SETTLE_MS) delay(5);
  vbat_mv = read_vbat_mv();
  LOG("[%5lu] boot: cua=%s pin=%u mV kenh_luu=%u seq=%lu\n", millis(), door ? "MO" : "DONG",
      vbat_mv, channel, (unsigned long)seq);

  // 3. ESP-NOW
  WiFi.mode(WIFI_STA);
  // ESP32-C3 Super Mini: anten/thiết kế RF kém, phát công suất tối đa thì gói bị hỏng.
  // 8.5 dBm là mức cộng đồng dùng ổn định (đã kiểm chứng: 20 dBm không ack, 8.5 dBm ack tốt).
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  esp_now_init();
  esp_now_register_send_cb(on_sent);
  esp_now_register_recv_cb(on_recv);
  set_channel(channel);
  send_event(EV_WAKE, door);

  // 4–5. Theo dõi cửa cho tới khi đứng yên đủ lâu rồi nhả nguồn
  uint32_t t_change = millis();
  bool released = false;
  bool on_usb = false;
  for (;;) {
    if (!on_usb && usb_host_present()) {
      on_usb = true;                  // chạy bằng USB: nhả nguồn pin ngay, không giữ lại nữa
      digitalWrite(PIN_HOLD, LOW);
      released = true;
      LOG("[%5lu] co USB host -> khong giu nguon pin\n", millis());
    }
    int d = read_door();
    if (d != door) {
      int s = read_door_stable();
      if (s != door) {
        door = s;
        if (released && !on_usb) {    // đã nhả mà vẫn sống: giữ nguồn lại để gửi cho chắc
          digitalWrite(PIN_HOLD, HIGH);
          released = false;
        }
        send_event(EV_CHANGE, door);
      }
      t_change = millis();
    }
    if (!released && (millis() - t_change >= STABLE_MS || millis() >= MAX_ON_MS)) {
      LOG("[%5lu] nha HOLD\n", millis());
      Serial.flush();
      digitalWrite(PIN_HOLD, LOW);    // mất nguồn ở đây; nếu còn sống thì chạy tiếp vòng lặp
      released = true;
    }
    delay(10);
  }
}

void loop() {}
