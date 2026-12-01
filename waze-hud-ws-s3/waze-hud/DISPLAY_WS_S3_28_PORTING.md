# Port sang Waveshare ESP32-S3-Touch-LCD-2.8

Board: ESP32-S3R8, 16 MB flash, 8 MB PSRAM, màn 2.8" IPS 240x320 (ST7789, SPI),
cảm ứng điện dung (V1: CST328, V2: CST3530 — xem nhãn mặt sau board).
Layout 320x240 landscape dùng chung với profile CYD 2.8".

## Chân GPIO (theo schematic Waveshare)

| Tín hiệu | GPIO | Ghi chú |
| --- | ---: | --- |
| LCD CS | 42 | SPI2 |
| LCD DC | 41 | |
| LCD SCK | 40 | 40 MHz |
| LCD MOSI | 45 | strapping pin, Waveshare vẫn dùng bình thường |
| LCD MISO | 46 | có nối dây nhưng không dùng (đặt -1) |
| LCD RST | 39 | reset riêng, driver tự reset |
| Backlight | 5 | PWM LEDC, active high (qua transistor) |
| BOOT | 0 | nhấn 1 lần: xoay, 2 lần: mirror, giữ: trạng thái/OTA |
| Touch SDA / SCL | 1 / 3 | I2C riêng (không phải bus IMU/RTC) |
| Touch RST / INT | 2 / 4 | RST active-low, INT kéo xuống khi chạm |

Không đụng tới: IMU/RTC I2C (10/11),
thẻ nhớ (14/15/16/17/18/21), I2S loa (38/47/48), pin (6/7/8).

## Build

Dùng ESP-IDF 5.5.5. File defaults của board này là độc lập, KHÔNG chồng lên
`sdkconfig.defaults` (file đó dành cho ESP32 thường).

```powershell
Remove-Item dependencies.lock -ErrorAction SilentlyContinue
idf.py set-target esp32s3
idf.py -B build-ws-s3 `
    -D SDKCONFIG=sdkconfig.ws_s3 `
    -D "SDKCONFIG_DEFAULTS=sdkconfig.ws_s3_28.defaults" `
    build
idf.py -B build-ws-s3 -D SDKCONFIG=sdkconfig.ws_s3 -p COMx flash monitor
```

Cổng Type-C là USB Serial/JTAG gốc (GPIO19/20). Nếu không thấy cổng COM, giữ BOOT,
nhấn RESET rồi thả BOOT để vào chế độ nạp.

Build mock (không cần điện thoại) để kiểm tra màn hình:
thêm `;sdkconfig.mock.defaults` vào SDKCONFIG_DEFAULTS.

## Kiểm tra lần đầu

1. Chạy mock trước: nền đen, chữ/hình đúng màu, hướng landscape.
2. Đỏ/xanh bị đảo: bật `CONFIG_WAZE_HUD_LCD_BGR_ORDER=y` (menuconfig → Waze HUD firmware).
3. Nền trắng thay vì đen, hoặc màu âm bản: đổi cài đặt "invert color" trong trang cấu hình HUD.
4. Hình ngược/gương: nhấn BOOT 1 lần (xoay 180°) hoặc 2 lần (mirror).

## Khác biệt so với bản CYD

- Đèn RGB cảnh báo quá tốc độ bị tắt (chân 4/16/17 trên board này là touch/thẻ nhớ).
- Cảm ứng chỉ dùng để nhận "đang chạm màn hình" (không đọc tọa độ): giữ ngón tay 3 giây
  để vào xác nhận OTA, giữ thêm 3 giây để bắt đầu, giống như giữ nút BOOT.
- Chân đèn nền cố định GPIO5, tùy chọn GPIO21/27 trong trang cấu hình bị bỏ qua.
- Chỉ báo pin vẫn tắt như bản CYD (board có ADC pin ở GPIO8, chia áp 3:1, chưa bật).
- Partition 16 MB: hai slot OTA 3 MB.
- PSRAM tắt (HUD chạy đủ trong RAM trong).

## Cảm ứng V1 (CST328) và V2 (CST3530)

Hai revision của board khác nhau chip cảm ứng; firmware tự nhận diện lúc chạy
(`touch/cap_touch.cpp`), nên cùng một file .bin chạy được trên cả hai:

| | V1 | V2 |
| --- | --- | --- |
| Chip | CST328 | CST3530 |
| Địa chỉ I2C | 0x1A | 0x58 |
| Địa chỉ thanh ghi | 2 byte | 4 byte |
| Khối báo cáo | 0xD000, số ngón = nibble thấp byte 5 | 0xD0070000 (9 byte), số ngón = nibble thấp byte 3 |
| Báo đã đọc (ack) | ghi 0 vào 0xD005, ghi 0xAB vào 0xD000 | ghi 0xD00002AB |

Menuconfig → Waze HUD firmware → "Touch controller" cho phép ép cứng V1 hoặc V2,
hoặc tắt hẳn cảm ứng (`WAZE_HUD_WS_TOUCH_ENABLE=n`) để chỉ dùng nút BOOT.
Log khi khởi động sẽ ghi "Touch controller detected: CST328 (V1)" hoặc "CST3530 (V2)".
CST3530 có thể "ngủ" cho tới lần chạm đầu tiên, nên nếu log báo chưa thấy chip thì
chạm vào màn hình một lần; firmware tự dò lại mỗi giây hoặc ngay khi chân INT xuống thấp.
Chân touch (1/2/3/4) lấy từ wiki Waveshare cho bản V1; bản V2 chưa kiểm chứng được
bằng tài liệu riêng, nên nếu V2 không nhận, kiểm tra lại chân với schematic V2.
