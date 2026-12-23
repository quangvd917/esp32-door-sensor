// MAC mà node gửi tới. Gateway tự nhận MAC này khi khởi động, nên node và gateway build từ cùng
// repo là nói chuyện được ngay, và thay board gateway thì không phải nạp lại node.
// Nên đổi 3 byte cuối thành số của riêng bạn. Giữ byte đầu là 0x02 (địa chỉ tự đặt).
// KHÔNG cắm hai gateway cùng MAC cùng lúc.
#pragma once
#ifndef GATEWAY_MAC
#define GATEWAY_MAC 0x02, 0xD0, 0x05, 0x00, 0x00, 0x01
#endif
