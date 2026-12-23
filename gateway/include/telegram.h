// Gửi Telegram ở task riêng: mất mạng thì giữ tin và thử lại, không làm chậm việc nhận tín hiệu cửa.
#pragma once
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include "settings.h"

enum TgState : uint8_t { TG_OFF, TG_WAIT_CHAT, TG_OK, TG_BAD_TOKEN, TG_RETRY };
static volatile TgState tg_state = TG_OFF;
struct TgMsg { char text[256]; };
static QueueHandle_t tg_queue;

static void telegram_send(const String &text) {
  if (!tg_queue || !cfg.tg_token.length()) return;
  TgMsg m, old;
  strlcpy(m.text, text.c_str(), sizeof m.text);
  if (xQueueSend(tg_queue, &m, 0) != pdTRUE) {  // đầy: bỏ tin cũ nhất
    xQueueReceive(tg_queue, &old, 0);
    xQueueSend(tg_queue, &m, 0);
  }
}

// Gọi một hàm của Bot API; trả mã HTTP (<0 = lỗi mạng)
static int tg_call(const char *method, const String &body, String *resp) {
  WiFiClientSecure tls;
  tls.setInsecure();  // không kiểm tra chứng chỉ (đơn giản cho DIY)
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(8000);
  if (!http.begin(tls, "https://api.telegram.org/bot" + cfg.tg_token + "/" + method)) return -100;
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  int code = http.POST(body);
  if (code > 0 && resp) *resp = http.getString();
  http.end();
  return code;
}

static String url_encode(const char *s) {
  String o;
  for (; *s; s++) {
    if (isalnum((unsigned char)*s) || *s == '-' || *s == '.' || *s == '_') o += *s;
    else { char h[4]; snprintf(h, sizeof h, "%%%02X", (uint8_t)*s); o += h; }
  }
  return o;
}

static int tg_post(const char *text) {
  return tg_call("sendMessage", "chat_id=" + url_encode(cfg.tg_chat.c_str()) + "&text=" + url_encode(text), nullptr);
}

// Người dùng chỉ cần nhắn bot một câu bất kỳ: lấy chat riêng đầu tiên trong getUpdates
static String tg_find_chat(const String &r) {
  const char *key = "\"chat\":{\"id\":";
  for (int i = r.indexOf(key); i >= 0; i = r.indexOf(key, i + 1)) {
    int a = i + strlen(key), e = r.indexOf('}', a);
    if (e < 0) break;
    if (r.substring(a, e).indexOf("\"type\":\"private\"") < 0) continue;
    String id;
    for (int k = a; k < e && (isdigit((unsigned char)r[k]) || r[k] == '-'); k++) id += r[k];
    if (id.length()) return id;
  }
  return "";
}

static bool tg_denied(int code) { return code == 401 || code == 404; }

static void tg_task(void *) {
  TgMsg m; bool have = false, ip_checked = false;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) { vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
    if (!cfg.tg_chat.length()) {
      if (tg_state != TG_BAD_TOKEN) tg_state = TG_WAIT_CHAT;
      String r;
      int code = tg_call("getUpdates", "limit=10&timeout=0", &r);
      if (tg_denied(code)) tg_state = TG_BAD_TOKEN;
      else if (code == 200) {
        tg_state = TG_WAIT_CHAT;
        String id = tg_find_chat(r);
        if (id.length()) {
          cfg.tg_chat = id;
          settings_put("chat", id);
          telegram_send("✅ Đã nối với gateway cảm biến cửa.");
          continue;
        }
      }
      vTaskDelay(pdMS_TO_TICKS(tg_state == TG_BAD_TOKEN ? 60000 : 5000));
      continue;
    }
    if (!ip_checked) {  // báo địa chỉ trang web khi IP mới/đổi, để không phải dò trong router
      ip_checked = true;
      String ip = WiFi.localIP().toString();
      Preferences p; p.begin("gwcfg", false);
      bool changed = !p.isKey("tg_ip") || p.getString("tg_ip") != ip;
      if (changed) p.putString("tg_ip", ip);
      p.end();
      if (changed) telegram_send("🌐 Xem trạng thái và cài đặt (khi đang dùng WiFi nhà): http://" + ip);
    }
    if (!have) have = xQueueReceive(tg_queue, &m, pdMS_TO_TICKS(1000)) == pdTRUE;
    if (!have) continue;
    int code = tg_post(m.text);
    if (code == 200 || code == 400) {  // 400: tin/chat không hợp lệ, gửi lại cũng vô ích
      if (code == 400) Serial.println("Telegram tu choi tin (400)");
      have = false;
      tg_state = code == 200 ? TG_OK : TG_RETRY;
      continue;
    }
    Serial.printf("Telegram loi %d, se thu lai\n", code);
    tg_state = tg_denied(code) ? TG_BAD_TOKEN : TG_RETRY;
    vTaskDelay(pdMS_TO_TICKS(tg_denied(code) || code == 403 ? 60000 : code == 429 ? 30000 : 5000));
  }
}

static void telegram_begin() {
  if (!cfg.tg_token.length()) return;
  tg_queue = xQueueCreate(32, sizeof(TgMsg));
  xTaskCreatePinnedToCore(tg_task, "telegram", 12288, nullptr, 1, nullptr, 1);
}
