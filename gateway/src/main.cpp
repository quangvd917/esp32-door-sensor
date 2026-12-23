// Gateway cảm biến cửa – ESP32-S3 DevKitC cắm USB.
// Nhận gói ESP-NOW từ node → in Serial, đẩy MQTT (kèm Home Assistant discovery), gửi Telegram.
//
// ESP-NOW dùng chung radio với WiFi: gateway ở đúng kênh của router, node tự quét kênh
// khi không nhận được ack và nhớ kênh trong NVS.

#include <Arduino.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <time.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <ping/ping_sock.h>
#include <esp_system.h>
#include "../../common/door_proto.h"
#include "../../common/gateway_mac.h"
#if __has_include("user_config.h")
#include "user_config.h"           // cấu hình riêng của bạn, không đưa lên git
#else
#include "config.example.h"   // chưa có user_config.h: cài đặt bằng điện thoại ở trang /setup
#endif
#include <DNSServer.h>
#include "settings.h"
#include "telegram.h"
#include "web_page.h"
#include "setup_page.h"

struct RxItem {
  uint8_t mac[6];
  DoorPacket pk;
  uint32_t rx_ms;
};

static QueueHandle_t rx_queue;
static WiFiClient mqtt_net;
static PubSubClient mqtt(mqtt_net);

// Trạng thái từng node để lọc gói trùng và phát hiện mất gói
struct NodeState {
  uint8_t mac[6];
  uint32_t last_seq;
  bool used, announced;
  // cho giao diện web
  uint8_t door, flags, channel;
  uint16_t vbat_mv;
  uint32_t last_seen_ms, last_change_ms, wakes, events, lost;
};

// Nhật ký sự kiện (RAM, mất khi gateway khởi động lại)
struct LogEntry {
  uint32_t ms;
  time_t epoch;     // 0 nếu chưa có giờ NTP
  uint8_t node, door, event, flags;
  uint16_t vbat_mv;
};
static LogEntry event_log[100];
static int log_head = 0, log_count = 0;
static WebServer web(80);
static bool ap_mode = false;
static DNSServer dns;                        // AP: mọi tên miền → trang cài đặt
static std::vector<String> seen_aps;         // tên WiFi quét được lúc khởi động
static uint32_t restart_at = 0;
static volatile uint8_t wifi_reason = 0;    // lý do rớt WiFi gần nhất (wifi_err_reason_t)
static NodeState nodes[8];

static bool has(const char *s) { return s && s[0]; }

static String mac_str(const uint8_t *m) {
  char b[18];
  snprintf(b, sizeof b, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  return b;
}

static String node_id(const uint8_t *m) {
  char b[16];
  snprintf(b, sizeof b, "door_%02x%02x%02x", m[3], m[4], m[5]);
  return b;
}

static String node_name(const uint8_t *m) {
  String s = mac_str(m);
  for (auto &n : names)
    if (s.equalsIgnoreCase(n.mac)) return n.name;
  return node_id(m);
}

static NodeState &node_state(const uint8_t *m) {
  for (auto &n : nodes)
    if (n.used && !memcmp(n.mac, m, 6)) return n;
  for (auto &n : nodes)
    if (!n.used) { n = {}; memcpy(n.mac, m, 6); n.used = true; return n; }
  return nodes[0];
}

// Callback ESP-NOW chạy trong task WiFi: chỉ đẩy vào queue, xử lý ở loop()
static void on_recv(const uint8_t *mac, const uint8_t *data, int len) {
  if (len != sizeof(DoorPacket)) return;
  RxItem it;
  memcpy(it.mac, mac, 6);
  memcpy(&it.pk, data, sizeof it.pk);
  if (it.pk.magic != DOOR_PROTO_MAGIC || it.pk.version != DOOR_PROTO_VERSION) return;
  it.rx_ms = millis();
  // Trả lời ngay kênh thật của gateway (node dùng để tự sửa kênh)
  if (!esp_now_is_peer_exist(mac)) {
    esp_now_peer_info_t p{};
    memcpy(p.peer_addr, mac, 6);
    p.channel = 0;  // kênh hiện tại
    esp_now_add_peer(&p);
  }
  uint8_t ch; wifi_second_chan_t sc;
  esp_wifi_get_channel(&ch, &sc);
  DoorReply r{DOOR_PROTO_MAGIC, DOOR_PROTO_VERSION, ch, it.pk.seq};
  esp_now_send(mac, (const uint8_t *)&r, sizeof r);
  xQueueSend(rx_queue, &it, 0);
}

// ---------- WiFi / MQTT / Telegram ----------

// Phát WiFi riêng của gateway (khi không có / không vào được WiFi nhà)
static void start_ap(uint8_t ch) {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SSID, AP_PASSWORD, ch);
  ap_mode = true;
  dns.start(53, "*", WiFi.softAPIP());
  Serial.printf("Phat WiFi \"%s\" (kenh %u) -> mo http://%s\n", AP_SSID, ch,
                WiFi.softAPIP().toString().c_str());
}

static void wifi_begin() {
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t i) {
                 wifi_reason = i.wifi_sta_disconnected.reason;
                 Serial.printf("[%8lu] WiFi rot, ly do %u\n", (unsigned long)millis(), wifi_reason);
               },
               ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.persistent(false);   // chỉ lưu WiFi ở settings.h
  WiFi.setHostname(MDNS_NAME);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);  // không ngủ modem, để không lỡ gói ESP-NOW
  if (cfg.ssid.length()) {
    WiFi.setAutoReconnect(true);
    WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());
    Serial.printf("Ket noi WiFi \"%s\"", cfg.ssid.c_str());
    for (int i = 0; i < 60 && WiFi.status() != WL_CONNECTED; i++) { delay(250); Serial.print('.'); }
    if (WiFi.status() == WL_CONNECTED)
      Serial.printf(" OK -> mo http://%s hoac http://%s.local\n",
                    WiFi.localIP().toString().c_str(), MDNS_NAME);
    else
      Serial.printf(" KHONG DUOC (ly do %u)\n", wifi_reason);
  }
  configTzTime("ICT-7", "pool.ntp.org", "time.google.com");  // giờ Việt Nam
  if (WiFi.status() != WL_CONNECTED) {
    WiFi.disconnect();
    int n = WiFi.scanNetworks();
    for (int i = 0; i < n; i++) {
      String id = WiFi.SSID(i);
      if (id.length() && id == cfg.ssid)
        Serial.printf("  thay router %s kenh %d, song %d dBm\n", WiFi.BSSIDstr(i).c_str(), WiFi.channel(i), WiFi.RSSI(i));
      bool dup = !id.length();
      for (auto &x : seen_aps) dup |= x == id;
      if (!dup && seen_aps.size() < 20) seen_aps.push_back(id);
    }
    WiFi.scanDelete();
    Serial.printf("  quet thay %d mang\n", n);
    esp_wifi_set_channel(ESPNOW_CHANNEL_NO_WIFI, WIFI_SECOND_CHAN_NONE);
    start_ap(ESPNOW_CHANNEL_NO_WIFI);
  }
  MDNS.begin(MDNS_NAME);
  MDNS.addService("http", "tcp", 80);
}

// ---------- Canh mạng ----------
// Đã gặp (2026-12-13): WiFi.status() vẫn báo CONNECTED nhưng không gói IP nào qua được nữa
// (ESP-NOW vẫn nhận tốt), kéo dài hàng giờ vì autoReconnect không kích hoạt. Vì vậy ping router
// định kỳ: mất trả lời NET_DEAD_MS → nối lại WiFi; quá NET_RESTART_MS → khởi động lại chip.
constexpr uint32_t NET_DEAD_MS    = 30000;
constexpr uint32_t NET_RESTART_MS = 180000;
constexpr uint32_t AP_RETRY_MS    = 300000;  // đang phát WiFi riêng vì lỡ router: thử lại sau 5 phút

static volatile uint32_t net_ok_ms = 0;      // lần cuối router trả lời (0 = chưa từng)
static uint32_t wifi_reconnects = 0;
static esp_ping_handle_t ping_h = nullptr;

static void ping_start() {
  if (ping_h) { esp_ping_stop(ping_h); esp_ping_delete_session(ping_h); ping_h = nullptr; }
  esp_ping_config_t c = ESP_PING_DEFAULT_CONFIG();
  ip_addr_t ip{};
  ip.type = IPADDR_TYPE_V4;
  ip.u_addr.ip4.addr = (uint32_t)WiFi.gatewayIP();
  c.target_addr = ip;
  c.count = ESP_PING_COUNT_INFINITE;
  c.interval_ms = 5000;
  c.timeout_ms = 2000;
  c.task_stack_size = 3072;
  esp_ping_callbacks_t cb{};
  cb.on_ping_success = [](esp_ping_handle_t, void *) { net_ok_ms = millis(); };
  if (esp_ping_new_session(&c, &cb, &ping_h) == ESP_OK) esp_ping_start(ping_h);
}

static void net_watch() {
  static uint32_t last_try = 0;
  static bool was_up = false;
  uint32_t now = millis();
  if (ap_mode) {  // có cấu hình WiFi nhà nhưng lúc khởi động không vào được (vd mất điện, router lên chậm)
    if (cfg.ssid.length() && now > AP_RETRY_MS && WiFi.softAPgetStationNum() == 0) ESP.restart();
    return;
  }
  bool up = WiFi.status() == WL_CONNECTED;
  if (up && !was_up) ping_start();           // IP router có thể đã đổi
  was_up = up;
  uint32_t ok = net_ok_ms;
  if (!ok) return;                           // router chưa từng trả lời ping: không canh được
  uint32_t dead = millis() - ok;
  if (dead < NET_DEAD_MS) return;
  if (dead > NET_RESTART_MS) {
    Serial.println("Mat mang qua lau -> khoi dong lai");
    Serial.flush();
    ESP.restart();
  }
  if (last_try && now - last_try < NET_DEAD_MS) return;
  last_try = now;
  wifi_reconnects++;
  Serial.printf("[%8lu] router khong tra loi %lu s (WiFi bao %s) -> noi lai WiFi\n",
                (unsigned long)now, (unsigned long)dead / 1000, up ? "van noi" : "mat");
  was_up = false;
  WiFi.disconnect();
  delay(100);
  WiFi.config(INADDR_NONE, INADDR_NONE, INADDR_NONE);  // xin lại IP bằng DHCP
  WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());
}

static void mqtt_announce(const uint8_t *mac) {
  if (!HA_DISCOVERY) return;
  String id = node_id(mac), name = node_name(mac), base = String(MQTT_BASE) + "/" + id;
  String dev = "\"dev\":{\"ids\":[\"" + id + "\"],\"name\":\"" + name +
               "\",\"mf\":\"DIY\",\"mdl\":\"ESP32-C3 latch door sensor\"}";
  String door = "{\"name\":\"Cua\",\"uniq_id\":\"" + id + "_door\",\"dev_cla\":\"door\","
                "\"stat_t\":\"" + base + "/state\",\"pl_on\":\"open\",\"pl_off\":\"closed\"," + dev + "}";
  String batt = "{\"name\":\"Pin\",\"uniq_id\":\"" + id + "_vbat\",\"dev_cla\":\"voltage\","
                "\"unit_of_meas\":\"V\",\"stat_cla\":\"measurement\",\"ent_cat\":\"diagnostic\","
                "\"stat_t\":\"" + base + "/vbat\"," + dev + "}";
  String low = "{\"name\":\"Pin yeu\",\"uniq_id\":\"" + id + "_low\",\"dev_cla\":\"battery\","
               "\"ent_cat\":\"diagnostic\",\"stat_t\":\"" + base + "/low_batt\","
               "\"pl_on\":\"1\",\"pl_off\":\"0\"," + dev + "}";
  mqtt.publish(("homeassistant/binary_sensor/" + id + "/door/config").c_str(), door.c_str(), true);
  mqtt.publish(("homeassistant/sensor/" + id + "/vbat/config").c_str(), batt.c_str(), true);
  mqtt.publish(("homeassistant/binary_sensor/" + id + "/low/config").c_str(), low.c_str(), true);
}

static void mqtt_loop(bool force = false) {
  if (!has(MQTT_HOST) || WiFi.status() != WL_CONNECTED) return;
  if (!mqtt.connected()) {
    static uint32_t last_try = 0;
    if (!force && last_try && millis() - last_try < 5000) return;
    last_try = millis();
    String cid = "door-gw-" + WiFi.macAddress();
    bool ok = has(MQTT_USER) ? mqtt.connect(cid.c_str(), MQTT_USER, MQTT_PASSWORD)
                             : mqtt.connect(cid.c_str());
    Serial.printf("MQTT %s:%d %s\n", MQTT_HOST, MQTT_PORT, ok ? "da ket noi" : "loi ket noi");
    if (ok)
      for (auto &n : nodes) n.announced = false;  // gửi lại discovery khi kết nối lại
  }
  mqtt.loop();
}

// Gửi một sự kiện; false = chưa gửi được (người gọi giữ lại)
static bool mqtt_publish(const RxItem &it, NodeState &ns) {
  if (!mqtt.connected()) return false;
  if (!ns.announced) { mqtt_announce(it.mac); ns.announced = true; }
  String base = String(MQTT_BASE) + "/" + node_id(it.mac);
  char v[12];
  snprintf(v, sizeof v, "%.2f", it.pk.vbat_mv / 1000.0f);
  if (!mqtt.publish((base + "/state").c_str(), it.pk.door ? "open" : "closed", true)) return false;
  mqtt.publish((base + "/vbat").c_str(), v, true);
  mqtt.publish((base + "/low_batt").c_str(), (it.pk.flags & FL_LOW_BATT) ? "1" : "0", true);
  return true;
}

// Sự kiện chờ gửi MQTT, giữ đúng thứ tự; đầy thì bỏ cái cũ nhất
static RxItem pending[32];
static int pend_head = 0, pend_count = 0;

static void mqtt_enqueue(const RxItem &it) {
  if (!has(MQTT_HOST)) return;
  if (pend_count == 32) { pend_head = (pend_head + 1) % 32; pend_count--; }
  pending[(pend_head + pend_count++) % 32] = it;
}

static void mqtt_flush() {
  while (pend_count && mqtt_publish(pending[pend_head], node_state(pending[pend_head].mac))) {
    pend_head = (pend_head + 1) % 32;
    pend_count--;
  }
}

// ---------- Xử lý gói ----------

static void handle(const RxItem &it) {
  NodeState &ns = node_state(it.mac);
  const DoorPacket &p = it.pk;
  bool dup = ns.last_seq && p.seq <= ns.last_seq && ns.last_seq - p.seq < 1000;
  if (dup) return;  // gói gửi lại (node không nhận được ack)
  uint32_t lost = (ns.last_seq && p.seq > ns.last_seq + 1) ? p.seq - ns.last_seq - 1 : 0;
  ns.last_seq = p.seq;
  ns.lost += lost;
  if (p.event == EV_WAKE) ns.wakes++;
  ns.events++;
  if (!ns.last_seen_ms || ns.door != p.door) ns.last_change_ms = it.rx_ms;
  ns.door = p.door; ns.flags = p.flags; ns.channel = p.channel; ns.vbat_mv = p.vbat_mv;
  ns.last_seen_ms = it.rx_ms;
  time_t now = time(nullptr);
  event_log[log_head] = {it.rx_ms, now > 1700000000 ? now : 0, (uint8_t)(&ns - nodes),
                         p.door, p.event, p.flags, p.vbat_mv};
  log_head = (log_head + 1) % 100;
  if (log_count < 100) log_count++;

  String name = node_name(it.mac);
  Serial.printf("[%8lu] %-12s %-6s cua=%-4s pin=%4u mV kenh=%u seq=%lu%s%s%s\n",
                (unsigned long)it.rx_ms, name.c_str(), p.event == EV_WAKE ? "WAKE" : "CHANGE",
                p.door ? "MO" : "DONG", p.vbat_mv, p.channel, (unsigned long)p.seq,
                (p.flags & FL_LOW_BATT) ? " PIN_YEU" : "", (p.flags & FL_RESCAN) ? " QUET_KENH" : "",
                lost ? (" MAT_" + String(lost) + "_GOI").c_str() : "");

  mqtt_enqueue(it);
  if (!mqtt.connected()) mqtt_loop(true);  // mất kết nối: thử nối lại ngay
  mqtt_flush();

  if (!p.door && !cfg.notify_close) return;
  String msg = (p.door ? String("🚪 ") + name + ": MỞ" : String("🔒 ") + name + ": ĐÓNG");
  if (now > 1700000000) { char t[24]; struct tm tmv; localtime_r(&now, &tmv); strftime(t, sizeof t, " lúc %H:%M:%S", &tmv); msg += t; }
  if (p.flags & FL_LOW_BATT) msg += "\n🪫 Pin yếu: " + String(p.vbat_mv / 1000.0f, 2) + " V, hãy sạc pin";
  telegram_send(msg);
}

// ---------- Giao diện web ----------

static String json_escape(const String &in) {
  String o;
  for (char c : in) {
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((uint8_t)c >= 0x20) o += c;
  }
  return o;
}

static void web_api() {
  uint32_t now_ms = millis();
  time_t now = time(nullptr);
  uint8_t ch; wifi_second_chan_t sc;
  esp_wifi_get_channel(&ch, &sc);
  String j;
  j.reserve(8192);
  j += "{\"uptime\":" + String(now_ms / 1000);
  j += ",\"epoch\":" + String(now > 1700000000 ? (long)now : 0L);
  j += ",\"channel\":" + String(ch);
  j += ",\"wifi\":\"" + String(ap_mode ? "AP " AP_SSID : (WiFi.status() == WL_CONNECTED ? json_escape(WiFi.SSID()) : String("mat ket noi"))) + "\"";
  j += ",\"rssi\":" + String(WiFi.RSSI()) + ",\"reconnects\":" + String(wifi_reconnects);
  j += ",\"reason\":" + String(wifi_reason) + ",\"pending\":" + String(pend_count);
  j += ",\"mqtt\":" + String(mqtt.connected() ? 1 : 0) + ",\"tg\":" + String((int)tg_state);
  j += ",\"nodes\":[";
  bool first = true;
  for (auto &n : nodes) {
    if (!n.used) continue;
    if (!first) j += ',';
    first = false;
    j += "{\"name\":\"" + json_escape(node_name(n.mac)) + "\",\"mac\":\"" + mac_str(n.mac) + "\"";
    j += ",\"door\":" + String(n.door) + ",\"vbat\":" + String(n.vbat_mv);
    j += ",\"low\":" + String((n.flags & FL_LOW_BATT) ? 1 : 0) + ",\"ch\":" + String(n.channel);
    j += ",\"seen\":" + String((now_ms - n.last_seen_ms) / 1000);
    j += ",\"changed\":" + String((now_ms - n.last_change_ms) / 1000);
    j += ",\"wakes\":" + String(n.wakes) + ",\"lost\":" + String(n.lost) + "}";
  }
  j += "],\"log\":[";
  for (int i = 0; i < log_count; i++) {
    const LogEntry &e = event_log[(log_head - 1 - i + 100) % 100];
    if (i) j += ',';
    j += "{\"ago\":" + String((now_ms - e.ms) / 1000) + ",\"t\":" + String((long)e.epoch);
    j += ",\"name\":\"" + json_escape(node_name(nodes[e.node].mac)) + "\"";
    j += ",\"door\":" + String(e.door) + ",\"ev\":" + String(e.event);
    j += ",\"vbat\":" + String(e.vbat_mv) + ",\"low\":" + String((e.flags & FL_LOW_BATT) ? 1 : 0) + "}";
  }
  j += "]}";
  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "application/json", j);
}

static void web_json(int code, const String &j) {
  web.sendHeader("Cache-Control", "no-store");
  web.send(code, "application/json", j);
}

// Header riêng bắt buộc trình duyệt hỏi CORS trước → trang web lạ không tự gửi lệnh vào đây được
static bool web_allowed() {
  if (web.header("X-Door") == "1") return true;
  web_json(403, "{\"error\":\"khong duoc phep\"}");
  return false;
}

static void restart_soon() { restart_at = (millis() + 1500) | 1; }

static void web_settings_get() {
  for (auto &n : nodes) {  // cảm biến lạ đã báo về → cho đặt tên
    if (!n.used) continue;
    bool known = false;
    for (auto &x : names) known |= x.mac.equalsIgnoreCase(mac_str(n.mac));
    if (!known && names.size() < 16) names.push_back({mac_str(n.mac), node_id(n.mac)});
  }
  String j = "{\"ssid\":\"" + json_escape(cfg.ssid) + "\",\"has_pass\":" + (cfg.pass.length() ? "true" : "false");
  j += String(",\"has_token\":") + (cfg.tg_token.length() ? "true" : "false");
  j += String(",\"close\":") + (cfg.notify_close ? "true" : "false") + ",\"tg\":" + String((int)tg_state) + ",\"aps\":[";
  for (size_t i = 0; i < seen_aps.size(); i++) j += String(i ? "," : "") + "\"" + json_escape(seen_aps[i]) + "\"";
  j += "],\"names\":[";
  for (size_t i = 0; i < names.size(); i++)
    j += String(i ? "," : "") + "{\"mac\":\"" + names[i].mac + "\",\"name\":\"" + json_escape(names[i].name) + "\"}";
  web_json(200, j + "]}");
}

static void web_settings_post() {
  if (!web_allowed()) return;
  String ssid = web.arg("ssid"), pass = web.arg("pass"), token = web.arg("token");
  if (!ssid.length() || ssid.length() > 32) return web_json(400, "{\"error\":\"tên WiFi không hợp lệ\"}");
  if (pass.length() && (pass.length() < 8 || pass.length() > 63)) return web_json(400, "{\"error\":\"mật khẩu WiFi phải từ 8 đến 63 ký tự\"}");
  bool token_ok = token.length() <= 80 && (!token.length() || token.indexOf(':') > 0);
  for (char c : token) token_ok &= isalnum((unsigned char)c) || c == ':' || c == '_' || c == '-';
  if (!token_ok) return web_json(400, "{\"error\":\"token Telegram không đúng dạng\"}");

  bool restart = false;
  if (ssid != cfg.ssid || pass.length()) {  // đổi tên WiFi mà để trống mật khẩu = mạng không mật khẩu
    cfg.ssid = ssid; cfg.pass = pass;
    settings_put("ssid", ssid); settings_put("pass", pass);
    restart = true;
  }
  if (token.length() && token != cfg.tg_token) {
    settings_put("token", token); settings_put("chat", "");  // cfg đổi sau khi khởi động lại (task Telegram đang đọc)
    restart = true;
  }
  cfg.notify_close = web.arg("close") == "1";
  { Preferences p; p.begin("gwcfg", false); p.putBool("close", cfg.notify_close); p.end(); }
  for (auto &n : names) {
    if (!web.hasArg("n_" + n.mac)) continue;
    String v = clean_text(web.arg("n_" + n.mac), 72);
    if (v.length()) n.name = v;
  }
  names_save();
  for (auto &n : nodes) n.announced = false;
  web_json(200, restart ? "{\"restart\":true}" : "{\"restart\":false}");
  if (restart) restart_soon();
}

static void web_begin() {
  static const char *hdr[] = {"X-Door"};
  web.collectHeaders(hdr, 1);
  web.on("/", [] {
    if (!cfg.ssid.length()) { web.sendHeader("Location", "/setup"); web.send(302, "text/plain", ""); return; }
    web.send_P(200, "text/html; charset=utf-8", WEB_PAGE);
  });
  web.on("/setup", [] { web.send_P(200, "text/html; charset=utf-8", SETUP_PAGE); });
  web.on("/api/state", web_api);
  web.on("/api/settings", HTTP_GET, web_settings_get);
  web.on("/api/settings", HTTP_POST, web_settings_post);
  web.on("/api/test", HTTP_POST, [] {
    if (!web_allowed()) return;
    if (ap_mode || !cfg.tg_token.length() || !cfg.tg_chat.length())
      return web_json(400, "{\"error\":\"Chưa nối được Telegram: cần vào WiFi nhà, lưu token và nhắn một câu cho bot trước.\"}");
    telegram_send("🔔 Tin thử từ gateway cảm biến cửa.");
    web_json(200, "{}");
  });
  web.on("/api/reset", HTTP_POST, [] {
    if (!web_allowed()) return;
    if (settings_clear()) web_json(200, "{}");
    else web_json(500, "{\"error\":\"Không xoá được, hãy thử lại sau khi khởi động lại.\"}");
    restart_soon();
  });
  web.onNotFound([] {
    if (ap_mode) {  // điện thoại dò mạng → tự bật trang cài đặt
      web.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/setup");
      web.send(302, "text/plain", "");
    } else web.send(404, "text/plain", "404");
  });
  web.begin();
}

// ---------- Đèn RGB trên board ----------
// Bình thường TẮT. Chớp xanh lá mờ khi nhận tín hiệu cửa; đỏ mờ khi mất WiFi/MQTT quá 15 s.
// DevKitC nối WS2812 vào GPIO48 (v1.0 và đa số board clone) hoặc GPIO38 (v1.1) → gửi cả hai chân.
constexpr uint8_t  LED_LEVEL   = 6;      // độ sáng 0..255
constexpr uint32_t LED_FAIL_MS = 15000;
static rmt_obj_t *led_rmt[2] = {};
static uint32_t led_flash_ms = 0;

static void led_write(uint8_t red, uint8_t green, uint8_t blue) {
  rmt_data_t d[24];
  uint32_t grb = ((uint32_t)green << 16) | ((uint32_t)red << 8) | blue;
  for (int i = 0; i < 24; i++) {          // tick 100 ns: bit 1 = 0.8/0.4 µs, bit 0 = 0.4/0.8 µs
    bool one = grb & (1UL << (23 - i));
    d[i].level0 = 1; d[i].duration0 = one ? 8 : 4;
    d[i].level1 = 0; d[i].duration1 = one ? 4 : 8;
  }
  for (auto *o : led_rmt) if (o) rmtWriteBlocking(o, d, 24);
}

static void led_begin() {
  const int pins[2] = {48, 38};
  for (int i = 0; i < 2; i++) {
    led_rmt[i] = rmtInit(pins[i], RMT_TX_MODE, RMT_MEM_64);
    if (led_rmt[i]) rmtSetTick(led_rmt[i], 100);
    else Serial.printf("LED GPIO%d: rmtInit loi\n", pins[i]);
  }
  delay(1);
  led_write(0, 0, 0);
}

static void led_loop() {
  static uint32_t good_ms = 0, sent_ms = 0;
  static int shown = -1;
  uint32_t now = millis(), ok = net_ok_ms;
  bool good = !ap_mode && tg_state != TG_BAD_TOKEN && tg_state != TG_RETRY && WiFi.status() == WL_CONNECTED && (!has(MQTT_HOST) || mqtt.connected())
              && (!ok || now - ok < LED_FAIL_MS || (int32_t)(now - ok) < 0);
  if (good) good_ms = now;
  int want = (led_flash_ms && now - led_flash_ms < 250) ? 2 : (now - good_ms > LED_FAIL_MS) ? 1 : 0;
  if (want == shown && now - sent_ms < 5000) return;   // gửi lại mỗi 5 s phòng LED bị nhiễu
  shown = want; sent_ms = now;
  led_write(want == 1 ? LED_LEVEL : 0, want == 2 ? LED_LEVEL : 0, 0);
}

void setup() {
#ifdef GATEWAY_MAC
  // Node gửi thẳng tới MAC này → board thay thế phải mang đúng MAC đó. Phải đặt trước khi bật WiFi.
  static const uint8_t gw_mac[6] = {GATEWAY_MAC};
  esp_err_t mac_err = esp_base_mac_addr_set(gw_mac);
#endif
  Serial.begin(115200);
  delay(300);
  led_begin();
  settings_load();
  rx_queue = xQueueCreate(16, sizeof(RxItem));
  wifi_begin();
  if (esp_now_init() != ESP_OK) Serial.println("esp_now_init LOI");
  esp_now_register_recv_cb(on_recv);
  if (has(MQTT_HOST)) { mqtt.setServer(MQTT_HOST, MQTT_PORT); mqtt.setBufferSize(768);
                        mqtt.setKeepAlive(60); mqtt.setSocketTimeout(5); }
  web_begin();
  if (!ap_mode) telegram_begin();

  uint8_t ch; wifi_second_chan_t sc;
  esp_wifi_get_channel(&ch, &sc);
#ifdef GATEWAY_MAC
  if (mac_err != ESP_OK) Serial.printf("Dat MAC loi: %s\n", esp_err_to_name(mac_err));
#endif
  Serial.printf("\n=== door gateway ===  MAC %s  kenh %u  WiFi:%s MQTT:%s Telegram:%s\n",
                WiFi.macAddress().c_str(), ch, cfg.ssid.length() ? "co" : "khong",
                has(MQTT_HOST) ? "co" : "khong", cfg.tg_token.length() ? "co" : "khong");
}

void loop() {
  RxItem it;
  while (xQueueReceive(rx_queue, &it, 0) == pdTRUE) { handle(it); led_flash_ms = millis() | 1; }
  led_loop();
  net_watch();
  mqtt_loop();
  mqtt_flush();
  web.handleClient();
  if (ap_mode) dns.processNextRequest();
  if (restart_at && (int32_t)(millis() - restart_at) >= 0) ESP.restart();

  if (Serial.available() && Serial.read() == 'z') {  // thử: giả lập mất mạng (bỏ IP, WiFi vẫn "nối")
    Serial.println("THU: bo IP");
    WiFi.config(IPAddress(10, 99, 99, 99), IPAddress(10, 99, 99, 1), IPAddress(255, 255, 255, 0));
  }

  static uint32_t t = 0;  // log kênh mỗi 10 phút (kênh có thể đổi nếu router đổi)
  if (millis() - t > 600000) {
    t = millis();
    uint8_t ch; wifi_second_chan_t sc;
    esp_wifi_get_channel(&ch, &sc);
    Serial.printf("[%8lu] gateway song, kenh %u, WiFi %s\n", millis(), ch,
                  WiFi.status() == WL_CONNECTED ? "OK" : "mat");
  }
  delay(5);
}
