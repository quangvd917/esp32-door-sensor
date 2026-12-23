// Cài đặt lưu trong NVS, sửa được từ trang /setup. Chưa lưu gì thì lấy mặc định trong config.example.h / user_config.h.
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <nvs_flash.h>
#include <vector>

struct Settings {
  String ssid, pass;         // WiFi nhà
  String tg_token, tg_chat;  // Telegram; chat rỗng → tự lấy từ tin nhắn đầu tiên gửi cho bot
  bool notify_close = false; // báo cả khi đóng cửa
};
static Settings cfg;

struct NameEntry { String mac, name; };
static std::vector<NameEntry> names;

static void settings_load() {
  Preferences p;
  p.begin("gwcfg", false);
  cfg.ssid     = p.isKey("ssid")  ? p.getString("ssid")  : String(WIFI_SSID);
  cfg.pass     = p.isKey("pass")  ? p.getString("pass")  : String(WIFI_PASSWORD);
  cfg.tg_token = p.isKey("token") ? p.getString("token") : String(TG_BOT_TOKEN);
  cfg.tg_chat  = p.isKey("chat")  ? p.getString("chat")  : String(TG_CHAT_ID);
  cfg.notify_close = p.getBool("close", false);
  String s = p.isKey("names") ? p.getString("names") : String();
  p.end();
  names.clear();
  for (auto &n : NODE_NAMES) names.push_back({n.mac, n.name});
  for (int i = 0; i < (int)s.length();) {  // mỗi dòng: MAC=Tên
    int e = s.indexOf('\n', i); if (e < 0) e = s.length();
    String l = s.substring(i, e); i = e + 1;
    if (l.length() < 19 || l[17] != '=') continue;
    String mac = l.substring(0, 17), nm = l.substring(18);
    bool hit = false;
    for (auto &n : names) if (n.mac.equalsIgnoreCase(mac)) { n.name = nm; hit = true; }
    if (!hit && names.size() < 16) names.push_back({mac, nm});
  }
}

static void settings_put(const char *key, const String &v) {
  Preferences p; p.begin("gwcfg", false); p.putString(key, v); p.end();
}

static void names_save() {
  String s;
  for (auto &n : names) s += n.mac + "=" + n.name + "\n";
  settings_put("names", s);
}

// Xoá cả phân vùng NVS: Preferences::clear() chỉ đánh dấu, mật khẩu cũ vẫn đọc lại được từ flash
static bool settings_clear() { nvs_flash_deinit(); return nvs_flash_erase() == ESP_OK; }

// Bỏ ký tự điều khiển, cắt còn tối đa max byte mà không cắt đôi ký tự UTF-8
static String clean_text(const String &in, size_t max) {
  String o;
  for (char c : in) if ((uint8_t)c >= 0x20 && c != 0x7f) o += c;
  o.trim();
  if (o.length() > max) {
    size_t n = max;
    while (n && ((uint8_t)o[n] & 0xC0) == 0x80) n--;
    o = o.substring(0, n);
  }
  return o;
}
