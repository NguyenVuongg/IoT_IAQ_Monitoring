# Supabase cho IAQ-EDU Monitor

## Cài đặt database

Với dự án đang chạy, giữ thiết bị đã đăng ký và áp dụng
[migration thống kê, phòng và lưu giữ](migrations/20261126000000_stats_rooms_retention.sql).
Với dự án mới, áp dụng [migration gốc](migrations/20261125000000_iaq_measurements.sql) trước,
rồi đăng ký thiết bị. Chạy migration bằng Supabase CLI hoặc SQL Editor với vai trò quản trị.
Bật Data API cho schema `public`.

Bật `pg_cron` qua Database → Extensions. Nếu extension chưa bật khi chạy migration,
sẽ có NOTICE và không tạo lịch. Sau khi bật, chạy lại SQL của migration mới để đăng ký job.
Job `iaq-measurements-retention-7d` chạy lúc 20:00 UTC mỗi ngày trên cấu hình UTC mặc định.
Nếu đã đổi `cron.timezone`, dùng múi giờ cố định (không đổi theo mùa) để lịch khớp UTC quanh năm.
Cũng có cơ chế dọn dự phòng ở khoảng 1% lượt ghi thành công.
Job xóa theo `received_at` và xóa phòng đã kết thúc khi phòng hết mẫu.
Các RPC loại mẫu ngoài thời hạn ngay cả trước khi job dọn.
[Xem cấu hình múi giờ và lịch của pg_cron](https://github.com/citusdata/pg_cron#setting-up-pg_cron).

```sql
select jobid, schedule, active from cron.job
where jobname = 'iaq-measurements-retention-7d';
```

## Quyền đọc thống kê

Mặc định `public_stats = true`. Người có URL, khóa công khai và mã thiết bị có thể
xem tên phòng và số liệu tổng hợp. Để khóa thống kê của một thiết bị:

```sql
update public.devices set public_stats = false where device_code = '...';
```

Kiểm tra quyền của `anon`. Ba cột đầu và hai cột cuối phải là `false`.
Bốn cột RPC ở giữa phải là `true`.

```sql
select
  has_table_privilege('anon', 'public.devices', 'select') as read_devices,
  has_table_privilege('anon', 'public.measurements', 'select') as read_measurements,
  has_table_privilege('anon', 'public.rooms', 'select') as read_rooms,
  has_function_privilege('anon', 'public.ingest_measurements(text,text,jsonb)', 'execute') as ingest,
  has_function_privilege('anon', 'public.list_rooms(text)', 'execute') as list_rooms,
  has_function_privilege('anon', 'public.stats_series(text,bigint,text,timestamptz,timestamptz,text)', 'execute') as stats_series,
  has_function_privilege('anon', 'public.stats_summary(text,bigint,text,timestamptz,timestamptz)', 'execute') as stats_summary,
  has_function_privilege('anon', 'public.export_measurements(text,text,timestamptz,timestamptz,bigint,integer)', 'execute')
    or has_function_privilege('anon', 'public.export_summary(text,text,timestamptz,timestamptz)', 'execute') as export,
  has_function_privilege('anon', 'public.purge_old_data()', 'execute') as purge;
```

## Đăng ký thiết bị mới

Tạo hai khóa ngẫu nhiên độc lập từ 32 đến 64 ký tự trong tập `A–Z`, `a–z`, `0–9`,
`_`, `-` (ví dụ `openssl rand -hex 32` hai lần). Schema gốc vẫn yêu cầu cả hai hash.
Cấp khóa gửi cho ESP32. Truyền các giá trị bằng tham số bind từ client PostgreSQL:

```sql
insert into public.devices (device_code, room_name, ingest_key_hash, export_key_hash)
values ($1, $2, extensions.crypt($3, extensions.gen_salt('bf', 10)),
               extensions.crypt($4, extensions.gen_salt('bf', 10)));
```

## Hợp đồng RPC

Gửi `POST` JSON tới `/rest/v1/rpc/<tên>` với khóa công khai trong header `apikey`.
Nếu dùng legacy anon JWT, thêm `Authorization: Bearer <anon-key>`.

| RPC | Tham số | Kết quả |
| --- | --- | --- |
| `ingest_measurements` | `device_code`, `ingest_key`, `rows` (tối đa 50 mẫu) | Số mẫu mới. Cặp `boot_id`, `uptime_s` trùng trong cùng thiết bị được bỏ qua. |
| `list_rooms` | `device_code` | Phòng đang hoạt động và phòng đã kết thúc còn mẫu trong thời hạn lưu. |
| `stats_series` | `device_code`, `room_id`, `metric`, `from`, `to`, `bucket` | Tối đa 200 điểm `{t, avg, min, max, n}`. |
| `stats_summary` | Như trên, bỏ `bucket` | Thống kê, giờ cực trị, độ phủ, tỷ lệ vượt ngưỡng, số mẫu thiếu giờ đo và so sánh kỳ trước. |

Mẫu có mã phòng mới đóng phòng hiện tại và mở một phòng mới. Nếu thiếu metadata,
RPC dùng phòng hiện tại hoặc tạo phòng `default` theo tên đã đăng ký.
Khi đọc, `room_id = null` chọn phòng hiện tại. Cận dưới bao gồm, cận trên loại trừ.
Mẫu dùng `recorded_at` khi có, dùng `received_at` khi thiếu. Chỉ CO₂ từ cảm biến
được tính. Tỷ lệ vượt ngưỡng tính trên các mẫu hợp lệ. Độ phủ so với một mẫu/phút.
`bucket` nhận `5min`, `15min`, `hour` hoặc `day` theo giờ Asia/Ho_Chi_Minh.
Nếu đã cài bản migration cũ, chạy lại migration thống kê để hỗ trợ nhóm 5 và 15 phút.
Ba RPC thống kê khai báo `statement_timeout = '3s'`. Data API dùng thiết lập này
khi PostgREST áp dụng cấu hình của hàm cho giao dịch.
[Tài liệu PostgREST](https://docs.postgrest.org/en/stable/references/transactions.html#hoisted-function-settings).

Script [measurements.sql](tests/measurements.sql) kiểm tra hợp đồng RPC xuất của
migration gốc, trước khi quyền xuất của `anon` bị thu hồi.
