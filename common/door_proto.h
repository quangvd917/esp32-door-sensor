// Giao thức ESP-NOW giữa node cảm biến cửa (ESP32-C3) và gateway (ESP32-S3).
#pragma once
#include <stdint.h>

#define DOOR_PROTO_MAGIC   0xD5u
#define DOOR_PROTO_VERSION 1

enum DoorEvent : uint8_t {
  EV_WAKE   = 0,   // gói đầu tiên sau khi được xung kích bật nguồn
  EV_CHANGE = 1,   // cửa đổi trạng thái trong lúc node đang chạy
};

enum DoorFlags : uint8_t {
  FL_LOW_BATT = 1 << 0,   // VBAT lúc nghỉ < ngưỡng
  FL_RESCAN   = 1 << 1,   // node vừa phải quét lại kênh WiFi
};

// Gateway trả lời mỗi gói hợp lệ bằng kênh WiFi thật của nó. Ở gần nhau, ESP-NOW vẫn
// nhận được dù lệch kênh, nên ack thôi chưa đủ để biết node đang đúng kênh.
struct __attribute__((packed)) DoorReply {
  uint8_t  magic;      // DOOR_PROTO_MAGIC
  uint8_t  version;
  uint8_t  channel;    // kênh gateway đang dùng
  uint32_t seq;        // seq của gói được trả lời
};

struct __attribute__((packed)) DoorPacket {
  uint8_t  magic;      // DOOR_PROTO_MAGIC
  uint8_t  version;    // DOOR_PROTO_VERSION
  uint8_t  event;      // DoorEvent
  uint8_t  door;       // 1 = mở, 0 = đóng
  uint16_t vbat_mv;    // điện áp pin đo lúc nghỉ (trước khi bật WiFi)
  uint8_t  flags;      // DoorFlags
  uint8_t  channel;    // kênh node đang dùng
  uint32_t seq;        // tăng dần, lưu NVS; gateway dùng để lọc trùng & phát hiện mất gói
};
