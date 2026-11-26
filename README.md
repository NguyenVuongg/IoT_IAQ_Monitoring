# IAQ-EDU Monitor

Firmware giám sát chất lượng không khí dùng ESP32, cảm biến PMS7003, SCD41, CCS811, màn hình TFT ST7789 và giao diện web truy cập qua Wi-Fi. Thiết bị lưu lịch sử trên LittleFS và có thể đồng bộ các mẫu mới lên Supabase.

## Chức năng

- Đọc bụi mịn từ PMS7003, CO₂/nhiệt độ/độ ẩm từ SCD41 và eCO₂/TVOC từ CCS811.
- Tính AQI từ PM2.5 và hiển thị trạng thái cảm biến, cảnh báo trên TFT và dashboard web.
- Dashboard có bốn tab Tổng quan, Giám sát, Xu hướng và Thiết bị. Giao diện hỗ trợ chế độ sáng/tối, đồng hồ, biểu đồ và dữ liệu demo.
- Kết nối Wi-Fi ở chế độ AP + STA; cấu hình mạng qua WiFiManager.
- Lưu tối đa 10.080 mẫu lịch sử, lấy mẫu mỗi 60 giây (xấp xỉ 7 ngày), theo dạng vòng trên LittleFS.
- Tab Xu hướng tự tải thống kê theo phòng, không cần nhập khóa. Cloud giữ 7 ngày và tự dọn dữ liệu cũ.
- OTA qua ElegantOTA khi web server đang chạy.

Khi SCD41 không khả dụng, firmware có thể đánh dấu CO₂ ước tính từ CCS811 là dữ liệu demo. Giá trị này không phải phép đo CO₂ trực tiếp.

## Phần cứng và chân kết nối

| Thiết bị/tín hiệu | GPIO ESP32 | Ghi chú |
| --- | ---: | --- |
| PMS7003 RX của ESP32 | 16 | Nối với TX của PMS7003 |
| PMS7003 TX của ESP32 | 17 | Nối với RX của PMS7003 |
| I²C SDA | 21 | Bus chung SCD41 và CCS811 |
| I²C SCL | 22 | Bus chung SCD41 và CCS811 |
| LED báo lỗi | 2 | `ERROR_LED` |
| Nút cấu hình | 25 | Giữ khoảng 5 giây để mở WiFiManager |
| Nút khởi động lại | 33 | Nút thường hở nối GPIO33 với GND khi nhấn |
| Buzzer | 26 | `BUZZER_PIN` |
| ST7789 SCLK / MOSI | 18 / 23 | SPI; không dùng chung bus I²C cảm biến |
| ST7789 RESET / DC / CS | 15 / 27 / 5 | Màn hình 240 × 240 |

SCD41 có địa chỉ I²C `0x62`; CCS811 thường dùng `0x5A` hoặc `0x5B`. Firmware quét bus lúc khởi động, khởi tạo cảm biến tìm thấy và thử khởi tạo lại SCD41 nếu cảm biến chưa sẵn sàng. Nối chung GND và kiểm tra sơ đồ chân theo đúng module thực tế.

Các chân được định nghĩa tại [src/config/hardware.h](src/config/hardware.h).

Nhấn nút GPIO33 để khởi động lại ESP32. Nút dùng pull-up nội và chỉ nhận lần nhấn tiếp theo sau khi đã nhả. Trong lúc cập nhật OTA, nút tạm khóa.

Còi thụ động MH-FMD nối chân I/O với GPIO26 và dùng chung GND với ESP32. Firmware phát PWM 2.500 Hz và giữ chân I/O ở mức HIGH khi im lặng, theo kiểu kích mức thấp của mô-đun. Còi kêu 3 tiếng khi SCD41 đo CO₂ vượt 3.000 ppm và lặp mỗi 13 giây nếu vẫn vượt ngưỡng. Có thể chỉnh ngưỡng, loại còi và mức kích trong `src/config/hardware.h`.

Để thử còi, gửi `b` trong Serial Monitor ở 115200 baud. Còi phát một tiếng ngắn và Serial hiện `[Buzzer] Manual test`. Khi vượt ngưỡng từ số đo SCD41 hợp lệ, Serial hiện `[Buzzer] CO2 alarm` và tab Giám sát hiện trạng thái cảnh báo ở cuối biểu đồ.

## Wi-Fi và truy cập giao diện

- SSID AP mặc định: `IAQ-EDU`; IP AP: `192.168.4.1`.
- AP mặc định không đặt mật khẩu. Chỉ dùng trong môi trường tin cậy; hãy cấu hình bảo vệ mạng trước khi triển khai công khai.
- Dashboard: mở `http://192.168.4.1/` khi kết nối vào AP của thiết bị, hoặc dùng IP của ESP32 khi cùng mạng Wi-Fi.
- Giữ nút cấu hình ở GPIO25 khoảng 5 giây để mở portal cấu hình Wi-Fi.
- Serial Monitor dùng baud rate **115200**.

Thông tin Wi-Fi, mã phòng và tên phòng được lưu bằng Preferences. Thay đổi cấu hình qua portal không làm thay đổi định dạng lịch sử LittleFS.

## Cấu hình Supabase

1. Áp dụng [migration thống kê, phòng và lưu giữ](supabase/migrations/20261126000000_stats_rooms_retention.sql) sau migration gốc và bật `pg_cron` theo [hướng dẫn Supabase](supabase/README.md). Giữ thiết bị đã đăng ký.
2. Giữ nút GPIO25 khoảng 5 giây để mở WiFiManager. Trong mục Wi-Fi, điền URL HTTPS của dự án, khóa công khai Supabase (publishable hoặc legacy anon), mã thiết bị và khóa gửi riêng của thiết bị. Để trống ô khóa khi muốn giữ giá trị đã lưu. Nếu đổi URL hoặc mã thiết bị, dùng khóa công khai và khóa gửi của đích mới.
3. Lưu cấu hình và đợi thiết bị khởi động lại. Kiểm tra `cloud` trong `/api/status` sau khi thiết bị kết nối Wi-Fi, đồng bộ NTP và lưu mẫu tiếp theo.

Có thể sao chép [secrets.example.h](src/config/secrets.example.h) thành `src/config/secrets.h` để đặt mặc định URL, khóa công khai, mã thiết bị và CA riêng nếu cần. Khóa gửi được nhập khi cấu hình thiết bị và lưu trong Preferences. Tab Xu hướng dùng khóa công khai từ `/api/info` và chỉ đọc số liệu tổng hợp khi `devices.public_stats` bật.

Để chuyển phòng, nhập mã và tên phòng mới trong WiFiManager. Khi Cloud nhận mẫu của mã mới, phòng cũ được đánh dấu đã kết thúc và vẫn xem được khi còn mẫu trong thời hạn lưu. Nếu chưa cấu hình mã phòng, Cloud dùng mã `default`.

WiFiManager và dashboard cục bộ dùng HTTP. Chỉ nhập khóa khi kết nối thiết bị qua mạng tin cậy. Bảo vệ quyền truy cập vật lý vào ESP32 vì người có quyền đọc flash có thể đọc Preferences nếu flash encryption chưa được bật.

Tác vụ cloud dùng HTTPS với bộ CA gốc rút gọn cho các chuỗi chứng chỉ phổ biến của Cloudflare. Nếu tên miền hoặc máy chủ riêng dùng CA khác, đặt PEM của CA đó qua `IAQ_SUPABASE_ROOT_CA` trong `secrets.h`. [Danh sách CA của Cloudflare](https://developers.cloudflare.com/ssl/reference/certificate-authorities/)

Tác vụ đợi NTP trước khi mở TLS, gửi tối đa 20 mẫu mỗi lô và lùi thời gian thử lại từ 2 giây đến 5 phút. Hàng đợi LittleFS có tối đa 1.024 mẫu. Khi hết chỗ, các mẫu cloud mới bị bỏ qua và `dropped` tăng. Hàng đợi gắn với URL và mã thiết bị. Khi chuyển sang đích khác, mẫu chờ của đích cũ được tính vào `dropped`. Cloud bắt đầu thu mẫu khi đã cấu hình. Có thể xuất dữ liệu từ các bản firmware cũ qua nguồn bộ nhớ thiết bị.

## API cục bộ

| Endpoint | Nội dung |
| --- | --- |
| `GET /api/status` | Số đo hiện tại, trạng thái cảm biến, `uptime_s`, `age_ms`, nguồn CO₂, trạng thái còi `buzzer` và trạng thái `cloud` |
| `GET /api/live-history` | Mẫu Giám sát trong 50 phút từ RAM. Trả mã lần khởi động `boot`, `uptime_ms` và các hàng `[uptime_ms, AQI, PM2.5, PM1.0, PM10, CO₂, TVOC, nhiệt độ × 10, độ ẩm × 10]`. Dùng `?boot=…&after=…` để lấy mẫu mới hơn mốc uptime cuối. |
| `GET /api/history?limit=120` | Các mẫu lịch sử cũ nhất đến mới nhất trong kết quả; giới hạn API từ 1 đến 240 mẫu |
| `GET /api/info` | Firmware, IP, trạng thái Wi-Fi, RSSI, heap, số mẫu lịch sử, `room_code`, `room_name` và `cloud` kèm `url`, `anon_key` công khai, `device_code`, và `publishable_key` nếu đã cấu hình loại khóa đó |
| `GET /api/export.csv?from=&to=` | CSV UTF-8 có BOM, đọc tuần tự từ LittleFS. Cận dưới bao gồm, cận trên loại trừ. Nhận Unix giây, `YYYY-MM-DD` (UTC) hoặc `YYYY-MM-DDTHH:MM:SSZ`. Bỏ trống hai cận để gồm mẫu thiếu giờ đo. |

Đối tượng `cloud` có `enabled`, `last_success_age_s`, `pending`, `dropped` và `last_error`. `last_success_age_s` là `null` cho đến lần gửi thành công đầu tiên của lần khởi động hiện tại.

Ring lịch sử giữ nguyên cấu trúc lưu uptime. Tệp thời gian riêng ghi nhận mã lần khởi động và giờ UTC cho API xuất CSV cục bộ. Trên Cloud, thống kê dùng giờ máy chủ nhận mẫu khi thiếu `recorded_at`.

## Giao diện web

- Source HTML/CSS/JavaScript thuần: [web/index.html](web/index.html).
- Khi chạy `pio run`, [tools/embed_web.py](tools/embed_web.py) nén trang thành gzip và sinh `src/network/web_assets.h`. Không sửa trực tiếp file sinh này; file được liệt kê trong `.gitignore`.
- Mở `http://192.168.4.1/?demo` để xem dashboard với dữ liệu demo trên trình duyệt, không cần cảm biến gửi số đo thật.
- Một số trạng thái demo: `?demo=loading`, `?demo=offline`, `?demo=history-empty`, `?demo=history-error`, `?demo=null`.
- Mở `/?demo#xu-huong` để xem thống kê demo của hai phòng. Nếu Cloud không truy cập được, tab dùng tối đa 240 mẫu cục bộ với giờ ước tính từ uptime. Lịch sử cục bộ không phân theo phòng.
- Tab Giám sát có một biểu đồ cho mỗi thông số. ESP32 giữ mẫu 50 phút gần nhất trong RAM, lấy mẫu mỗi 5 giây kể cả khi web đóng hoặc Wi‑Fi ngắt. Biểu đồ nạp lại mẫu khi mở web và ghi giờ Việt Nam trên trục thời gian. Bộ đệm bắt đầu lại sau khi ESP32 khởi động lại. `/?demo=alarm#giam-sat` mô phỏng trạng thái CO₂ vượt ngưỡng.

## Build, nạp firmware và mở Serial Monitor

Cài PlatformIO và các dependency đã khai báo trong `platformio.ini`. Với Windows, đường dẫn dự án có ký tự tiếng Việt có thể làm một số công cụ linker lỗi khi tạo file trung gian. Có thể đặt thư mục build riêng bằng đường dẫn ASCII:

```powershell
$env:PLATFORMIO_BUILD_DIR = 'C:\pio-build-iaq'
pio run
pio run --target upload --upload-port COM3
pio device monitor --port COM3 --baud 115200
```

Đổi `COM3` theo cổng thiết bị trong Device Manager. Đóng Serial Monitor trước khi nạp firmware; nếu cổng báo bận, tìm và đóng tiến trình `platformio device monitor` hoặc chương trình khác đang dùng cổng.

Build giữ nguyên bảng phân vùng ESP32 hiện có. Để dành flash trong mỗi phân vùng OTA, build dùng TLS ở chế độ máy khách, tắt log Arduino cấp thư viện và rút gọn mô tả lỗi mbedTLS thành mã số. Các log `Serial` của ứng dụng vẫn hoạt động.

## OTA và lưu ý triển khai

ElegantOTA chỉ được bật khi đã đặt `IAQ_OTA_USERNAME` và `IAQ_OTA_PASSWORD` trong `src/config/secrets.h` (sao chép từ file mẫu). Firmware mặc định tắt OTA nếu thiếu một trong hai giá trị. Không lưu thông tin xác thực trong repository công khai.

## Cấu trúc source

- `src/main.cpp`: điểm vào Arduino `setup()` và `loop()`.
- `src/app/application.cpp`, `src/app/application.h`: tác vụ ứng dụng, cảm biến, TFT, Wi-Fi, API và LittleFS.
- `src/cloud/supabase_sync.cpp`, `src/cloud/supabase_sync.h`: cấu hình, thời gian UTC, hàng đợi và đồng bộ Supabase.
- `src/cloud/supabase_ca.S`: các CA gốc công khai dùng cho HTTPS trong giới hạn dung lượng phân vùng OTA.
- `src/config/hardware.h`: phiên bản firmware và ánh xạ GPIO.
- `src/network/web_page.cpp`, `src/network/web_page.h`: phục vụ trang web đã nén.
- `src/sensors/air_quality.cpp`, `src/sensors/air_quality.h`: tính toán chất lượng không khí.
- `web/index.html`: dashboard web.
- `tools/embed_web.py`: tạo header gzip từ dashboard khi build.
- `I2C_FIX_REPORT.md`: lịch sử chẩn đoán lỗi I²C và hướng dẫn kiểm tra phần cứng.

## Chẩn đoán nhanh

- Nếu log báo không tìm thấy thiết bị I²C, xác nhận SDA GPIO21, SCL GPIO22, nguồn và GND; sau đó xem [I2C_FIX_REPORT.md](I2C_FIX_REPORT.md).
- Nếu upload báo COM port bận, đóng Serial Monitor rồi nạp lại.
- Nếu dashboard không tải, kiểm tra đã kết nối đúng AP/Wi-Fi và thử truy cập IP thiết bị.
- Nếu lịch sử cloud ngừng tăng, kiểm tra `cloud.last_error` và `cloud.pending`. Mất Wi-Fi hoặc chưa có NTP có thể khiến mẫu đang chờ trong LittleFS.
