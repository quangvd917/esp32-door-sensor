// Không bắt buộc: WiFi, Telegram và tên cửa cài được bằng điện thoại ở trang /setup.
// Muốn điền sẵn (hoặc dùng MQTT) thì copy file này thành user_config.h rồi sửa ở đó, đừng điền mật khẩu vào đây.
// Để trống chuỗi nào thì tắt tính năng đó.
#pragma once

// WiFi của router. Để trống → gateway chỉ in log qua Serial, dùng kênh ESPNOW_CHANNEL_NO_WIFI.
#define WIFI_SSID      ""
#define WIFI_PASSWORD  ""
#define ESPNOW_CHANNEL_NO_WIFI 1

// Không có / không vào được WiFi nhà → gateway tự phát WiFi này, mở http://192.168.4.1
#define AP_SSID        "DoorGateway"
#define AP_PASSWORD    "cambiencua"       // tối thiểu 8 ký tự
// Tên mạng nội bộ: http://door-gateway.local (khi đã vào WiFi nhà)
#define MDNS_NAME      "door-gateway"

// MQTT (Home Assistant: Mosquitto add-on). Để trống MQTT_HOST → tắt.
#define MQTT_HOST      ""
#define MQTT_PORT      1883
#define MQTT_USER      ""
#define MQTT_PASSWORD  ""
#define MQTT_BASE      "door_sensor"      // topic: door_sensor/<node>/...
#define HA_DISCOVERY   1                  // tự tạo thiết bị trong Home Assistant

// Telegram: tạo bot với @BotFather, lấy chat id bằng @userinfobot. Để trống → tắt.
#define TG_BOT_TOKEN   ""
#define TG_CHAT_ID     ""

// Tên thân thiện cho từng node (theo MAC). Node không có trong bảng → tên "door_xxxxxx".
struct NodeName { const char *mac; const char *name; };
static const NodeName NODE_NAMES[] = {
  // {"AA:BB:CC:DD:EE:FF", "Cửa chính"},
};
