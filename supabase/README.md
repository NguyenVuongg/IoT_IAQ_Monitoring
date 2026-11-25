# Supabase cho IAQ-EDU Monitor

## Cài đặt database

Áp dụng [migration IAQ](migrations/20261125000000_iaq_measurements.sql) bằng Supabase CLI, hoặc chạy nội dung migration trong SQL Editor với vai trò quản trị database. Migration sử dụng `pgcrypto` trong schema `extensions`. Thực hiện trên dự án có Data API bật và expose schema `public`. [Tài liệu Data API của Supabase](https://supabase.com/docs/guides/api/creating-routes)

Migration bật RLS và thu hồi quyền trực tiếp của `anon` và `authenticated` trên hai bảng và các sequence. `anon` chỉ được gọi ba RPC IAQ, mỗi RPC kiểm tra khóa đúng loại cho thiết bị. Chọn khóa **publishable** hoặc **legacy anon** ở mục API Keys. Gửi khóa publishable bằng header `apikey`. Với legacy anon, gửi thêm `Authorization: Bearer <anon-key>`. [Tài liệu khóa API của Supabase](https://supabase.com/docs/guides/getting-started/api-keys)

## Đăng ký thiết bị

Trên máy quản trị, tạo hai khóa ngẫu nhiên độc lập và lưu trong trình quản lý mật khẩu. Khóa nhận từ 32 đến 64 ký tự trong tập `A–Z`, `a–z`, `0–9`, `_`, `-`. Ví dụ, chạy `openssl rand -hex 32` hai lần. Chỉ chuyển khóa gửi cho người cấu hình thiết bị và khóa xuất cho người cần tải dữ liệu.

Chạy câu lệnh sau qua client PostgreSQL hỗ trợ truyền tham số. Truyền bí mật từ trình quản lý mật khẩu vào `$3` và `$4` tại thời điểm chạy. Giữ bí mật ngoài lịch sử câu lệnh và bản sao SQL.

```sql
insert into public.devices (device_code, room_name, ingest_key_hash, export_key_hash)
values ($1, $2, extensions.crypt($3, extensions.gen_salt('bf', 10)),
               extensions.crypt($4, extensions.gen_salt('bf', 10)));
```

`$1` là mã thiết bị 1–64 ký tự với cùng tập ký tự như khóa. `$2` là tên phòng. Khi xoay khóa cho thiết bị, cập nhật cột hash tương ứng với bcrypt salt mới và cấp lại khóa cho đúng người dùng hoặc thiết bị.

## Hợp đồng RPC

Gửi `POST` với `Content-Type: application/json` tới `/rest/v1/rpc/<tên>`.

| RPC | Tham số | Kết quả |
| --- | --- | --- |
| `ingest_measurements` | `device_code`, `ingest_key`, `rows` (mảng từ 0 đến 50 mẫu) | Số mẫu mới được chèn. Gửi lại cùng `device_id`, `boot_id`, `uptime_s` sẽ không tạo thêm bản ghi. |
| `export_summary` | `device_code`, `export_key`, `from`, `to` | `count`, `first_at`, `last_at`, `without_recorded_at`, `last_id`. |
| `export_measurements` | `device_code`, `export_key`, `from`, `to`, `after_id`, `limit` | Mảng JSON tăng dần theo `id`. Dùng `after_id = 0` ở trang đầu. Trang sau dùng ID cuối trang trước. `limit` tối đa 5.000. |

Giá trị `from` bao gồm cận dưới và `to` loại trừ cận trên. Gửi `null` cho cận mở. Các RPC xuất lọc theo `coalesce(recorded_at, received_at)`. Khóa sai hoặc mã thiết bị không tồn tại trả SQLSTATE `42501`. ID và con trỏ xuất ở dạng chuỗi thập phân để trình duyệt giữ chính xác giá trị `bigint`.

`recorded_at` lưu thời gian UTC khi có NTP hoặc ước tính được trong cùng lần khởi động. `received_at` do database tạo. Nếu `recorded_at` là `null`, database đặt `time_source = 'received'` và giữ trống thời điểm đo.

Database giữ dữ liệu vô thời hạn mặc định. Migration có ví dụ `pg_cron` dạng comment nếu dự án cần chính sách lưu giữ riêng.

## Nghiệm thu SQL

Chạy [measurements.sql](tests/measurements.sql) bằng vai trò quản trị sau migration. Script tạo một thiết bị thử, chuyển sang `anon`, kiểm tra khóa sai, quyền đọc trực tiếp, chống trùng, giới hạn lô và trang xuất, phân trang và lọc thời gian. Transaction rollback dữ liệu thử nghiệm.
