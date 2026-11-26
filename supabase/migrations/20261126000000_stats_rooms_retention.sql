begin;

alter table public.devices add column if not exists public_stats boolean not null default true;

create table if not exists public.rooms (
  id bigint generated always as identity primary key,
  device_id bigint not null references public.devices(id),
  room_code text not null check (char_length(room_code) between 1 and 64),
  room_name text not null check (room_name <> ''),
  started_at timestamptz not null default now(),
  ended_at timestamptz check (ended_at >= started_at),
  unique (device_id, id)
);
create unique index if not exists rooms_one_active on public.rooms (device_id) where ended_at is null;
alter table public.rooms enable row level security;
revoke all on public.rooms, public.rooms_id_seq from public, anon, authenticated;

alter table public.measurements add column if not exists room_id bigint;
do $$
begin
  if not exists (select from pg_constraint
                 where conrelid = 'public.measurements'::regclass and conname = 'measurements_room_fk') then
    alter table public.measurements add constraint measurements_room_fk
      foreign key (device_id, room_id) references public.rooms(device_id, id);
  end if;
end;
$$;

-- Preserve measurements created before the device sent room metadata.
insert into public.rooms(device_id, room_code, room_name, started_at)
select d.id, 'default', coalesce(nullif(d.room_name, ''), 'default'), min(m.received_at)
from public.devices d join public.measurements m on m.device_id = d.id
where m.room_id is null
group by d.id
on conflict (device_id) where ended_at is null do nothing;

update public.measurements m set room_id = r.id
from public.rooms r
where m.room_id is null and r.device_id = m.device_id and r.ended_at is null;
alter table public.measurements alter column room_id set not null;
create index if not exists measurements_room_time on public.measurements
  (room_id, (coalesce(recorded_at, received_at)));
create index if not exists measurements_received_at on public.measurements (received_at);

create or replace function public.purge_old_data()
returns void
language plpgsql security definer set search_path = ''
as $$
declare
  cutoff timestamptz := now() - interval '168 hours';
  removed integer;
begin
  if not pg_try_advisory_xact_lock(20261126, 1) then return; end if;
  loop
    delete from public.measurements m using (
      select id from public.measurements where received_at < cutoff
      order by received_at limit 2000 for update skip locked
    ) old where m.id = old.id;
    get diagnostics removed = row_count;
    exit when removed < 2000;
  end loop;
  delete from public.rooms r
  where r.id in (
    select ended.id from public.rooms ended
    where ended.ended_at is not null
      and not exists (select from public.measurements m where m.room_id = ended.id)
    for update skip locked
  );
end;
$$;
revoke all on function public.purge_old_data() from public, anon, authenticated;

create or replace function public.ingest_measurements(device_code text, ingest_key text, rows jsonb)
returns integer
language plpgsql security definer set search_path = ''
as $$
declare
  target_id bigint;
  key_hash text;
  default_name text;
  active_room public.rooms%rowtype;
  sample record;
  wanted_code text;
  wanted_name text;
  inserted integer := 0;
begin
  select d.id, d.ingest_key_hash into target_id, key_hash
  from public.devices d where d.device_code = $1;
  if key_hash is null or $2 is null or $2 !~ '^[A-Za-z0-9_-]{32,64}$'
     or extensions.crypt($2, key_hash) is distinct from key_hash then
    raise insufficient_privilege using message = 'Invalid device credentials';
  end if;
  if jsonb_typeof($3) is distinct from 'array' then
    raise invalid_parameter_value using message = 'rows must be an array';
  end if;
  if jsonb_array_length($3) > 50 then
    raise invalid_parameter_value using message = 'Maximum batch size is 50';
  end if;

  -- Serialize room transitions and deduplication for this device.
  select d.room_name into default_name from public.devices d
  where d.id = target_id and d.ingest_key_hash = key_hash for no key update;
  if not found then
    raise insufficient_privilege using message = 'Invalid device credentials';
  end if;
  select r.* into active_room from public.rooms r
  where r.device_id = target_id and r.ended_at is null;

  for sample in
    select r.* from jsonb_array_elements($3) with ordinality as item(value, position)
    cross join lateral jsonb_to_record(item.value) as r(
      boot_id text, uptime_s bigint, recorded_at timestamptz, time_source text,
      co2_ppm integer, co2_source text, pm1_0 integer, pm2_5 integer, pm10 integer,
      aqi integer, temperature_c numeric, humidity_pct numeric, tvoc_ppb integer, eco2_ppm integer,
      room_code text, room_name text
    ) order by item.position
  loop
    -- Retries of a batch that changed rooms must not reopen an old room.
    if exists (select from public.measurements m where m.device_id = target_id
               and m.boot_id = sample.boot_id and m.uptime_s = sample.uptime_s) then
      continue;
    end if;
    wanted_code := nullif(btrim(sample.room_code), '');
    wanted_name := nullif(btrim(sample.room_name), '');
    if active_room.id is null or (wanted_code is not null and wanted_code <> active_room.room_code) then
      if active_room.id is not null then
        update public.rooms set ended_at = greatest(clock_timestamp(), started_at) where id = active_room.id;
      end if;
      insert into public.rooms(device_id, room_code, room_name, started_at)
      values (target_id, coalesce(wanted_code, 'default'),
              coalesce(case when wanted_code is not null then wanted_name end,
                       nullif(default_name, ''), 'default'), clock_timestamp())
      returning * into active_room;
    elsif wanted_code is not null and wanted_name is not null and active_room.room_name <> wanted_name then
      update public.rooms set room_name = wanted_name where id = active_room.id
      returning * into active_room;
    end if;
    insert into public.measurements (
      device_id, room_id, boot_id, uptime_s, recorded_at, time_source, co2_ppm, co2_source,
      pm1_0, pm2_5, pm10, aqi, temperature_c, humidity_pct, tvoc_ppb, eco2_ppm
    ) values (
      target_id, active_room.id, sample.boot_id, sample.uptime_s, sample.recorded_at,
      case when sample.recorded_at is null then 'received' else sample.time_source end,
      sample.co2_ppm, coalesce(sample.co2_source, 'unavailable'), sample.pm1_0, sample.pm2_5,
      sample.pm10, sample.aqi, sample.temperature_c, sample.humidity_pct, sample.tvoc_ppb, sample.eco2_ppm
    );
    inserted := inserted + 1;
  end loop;
  if inserted > 0 and random() < 0.01 then perform public.purge_old_data(); end if;
  return inserted;
end;
$$;

create or replace function public.stats_device_id(code text)
returns bigint
language plpgsql stable set search_path = ''
as $$
declare
  target_id bigint;
begin
  select d.id into target_id from public.devices d where d.device_code = code and d.public_stats;
  if target_id is null then
    raise insufficient_privilege using message = 'Statistics are not public';
  end if;
  return target_id;
end;
$$;

create or replace function public.stats_samples(
  target_device bigint, target_room bigint, metric text, lo timestamptz, hi timestamptz
)
returns table (t timestamptz, v numeric, without_time boolean)
language sql stable set search_path = ''
as $$
  select coalesce(m.recorded_at, m.received_at), case $3
    when 'co2_ppm' then m.co2_ppm
    when 'pm1_0' then m.pm1_0 when 'pm2_5' then m.pm2_5 when 'pm10' then m.pm10
    when 'tvoc_ppb' then m.tvoc_ppb when 'eco2_ppm' then m.eco2_ppm
    when 'temperature_c' then m.temperature_c when 'humidity_pct' then m.humidity_pct
    when 'aqi' then m.aqi end, m.recorded_at is null
  from public.measurements m
  where m.room_id = coalesce($2, (
    select id from public.rooms where device_id = $1 and ended_at is null
  )) and m.device_id = $1
    and ($3 <> 'co2_ppm' or m.co2_source = 'sensor')
    and m.received_at >= now() - interval '168 hours'
    and coalesce(m.recorded_at, m.received_at) >= $4
    and coalesce(m.recorded_at, m.received_at) < $5;
$$;

create or replace function public.stats_metric_threshold(metric text)
returns numeric
language plpgsql immutable set search_path = ''
as $$
begin
  case metric
    when 'co2_ppm' then return 1500;
    when 'pm2_5' then return 65;
    when 'aqi' then return 150;
    when 'pm1_0', 'pm10', 'tvoc_ppb', 'eco2_ppm', 'temperature_c', 'humidity_pct' then return null;
    else raise invalid_parameter_value using message = 'Invalid metric';
  end case;
end;
$$;

create or replace function public.list_rooms(device_code text)
returns jsonb
language plpgsql stable security definer set search_path = '' set statement_timeout = '3s'
set timezone = 'Asia/Ho_Chi_Minh'
as $$
declare
  target_id bigint := public.stats_device_id($1);
  result jsonb;
begin
  select coalesce(jsonb_agg(jsonb_build_object(
    'room_id', r.id::text, 'room_code', r.room_code, 'room_name', r.room_name,
    'started_at', r.started_at, 'ended_at', r.ended_at
  ) order by (r.ended_at is not null), r.started_at desc, r.id desc), '[]')
  into result from public.rooms r where r.device_id = target_id and (
    r.ended_at is null or exists (
      select from public.measurements m where m.room_id = r.id
        and m.received_at >= now() - interval '168 hours'
    )
  );
  return result;
end;
$$;

create or replace function public.stats_series(
  device_code text, room_id bigint, metric text, "from" timestamptz, "to" timestamptz, bucket text
)
returns jsonb
language plpgsql stable security definer set search_path = '' set statement_timeout = '3s'
set timezone = 'Asia/Ho_Chi_Minh'
as $$
declare
  target_id bigint := public.stats_device_id($1);
  lo timestamptz := least(now(), greatest($4, now() - interval '168 hours'));
  hi timestamptz := greatest(now() - interval '168 hours', least($5, now()));
  short_step interval := case $6 when '5min' then interval '5 minutes'
                                when '15min' then interval '15 minutes' end;
  result jsonb;
begin
  perform public.stats_metric_threshold($3);
  if short_step is null and ($6 is null or $6 not in ('hour', 'day')) then
    raise invalid_parameter_value using message = 'Invalid bucket';
  end if;
  select coalesce(jsonb_agg(to_jsonb(s) order by s.t), '[]') into result from (
    select case when short_step is null then date_trunc($6, x.t)
                else date_bin(short_step, x.t, timestamptz '2000-01-01 00:00:00+07') end as t,
           avg(x.v), min(x.v), max(x.v), count(*) as n
    from public.stats_samples(target_id, $2, $3, lo, hi) x
    where x.v is not null group by 1 order by 1 limit 200
  ) s;
  return result;
end;
$$;

create or replace function public.stats_summary(
  device_code text, room_id bigint, metric text, "from" timestamptz, "to" timestamptz
)
returns jsonb
language plpgsql stable security definer set search_path = '' set statement_timeout = '3s'
set timezone = 'Asia/Ho_Chi_Minh'
as $$
declare
  target_id bigint := public.stats_device_id($1);
  cutoff timestamptz := now() - interval '168 hours';
  lo timestamptz := least(now(), greatest($4, cutoff));
  hi timestamptz := greatest(cutoff, least($5, now()));
  prev_lo timestamptz := lo - (hi - lo);
  threshold numeric := public.stats_metric_threshold($3);
  prev_avg numeric;
  prev_max numeric;
  result jsonb;
begin
  if hi > lo and prev_lo >= cutoff then
    select avg(v), max(v) into prev_avg, prev_max
    from public.stats_samples(target_id, $2, $3, prev_lo, lo);
  end if;
  with scoped as materialized (
    select * from public.stats_samples(target_id, $2, $3, lo, hi)
  ), samples as (
    select * from scoped where v is not null
  )
  select jsonb_build_object(
    'avg', avg(v), 'min', min(v), 'max', max(v),
    'min_at', (select t from samples order by v, t limit 1),
    'max_at', (select t from samples order by v desc, t limit 1),
    'n', count(*),
    'above_pct', case when threshold is not null
      then 100.0 * count(*) filter (where v > threshold) / nullif(count(*), 0) end,
    'coverage_pct', case when hi > lo then least(100, count(*) * 6000.0 / extract(epoch from hi - lo)) end,
    'without_recorded_at', (select count(*) from scoped where without_time),
    'prev_avg', prev_avg, 'prev_max', prev_max
  ) into result from samples;
  return result;
end;
$$;

revoke all on function public.stats_device_id(text),
  public.stats_samples(bigint, bigint, text, timestamptz, timestamptz),
  public.stats_metric_threshold(text) from public, anon, authenticated;
revoke all on function public.list_rooms(text),
  public.stats_series(text, bigint, text, timestamptz, timestamptz, text),
  public.stats_summary(text, bigint, text, timestamptz, timestamptz) from public, anon, authenticated;
grant execute on function public.list_rooms(text),
  public.stats_series(text, bigint, text, timestamptz, timestamptz, text),
  public.stats_summary(text, bigint, text, timestamptz, timestamptz) to anon;
revoke execute on function public.export_measurements(text, text, timestamptz, timestamptz, bigint, integer),
  public.export_summary(text, text, timestamptz, timestamptz) from anon;

do $$
declare
  scheduled_at timestamp := timestamptz '2026-01-01 20:00:00+00'
    at time zone coalesce(nullif(current_setting('cron.timezone', true), ''), 'GMT');
begin
  if not exists (select from pg_extension where extname = 'pg_cron') then
    raise notice 'pg_cron is not enabled. Retention falls back to ingest until scheduling is configured.';
    return;
  end if;
  -- A named job is updated in place when the migration is rerun.
  perform cron.schedule('iaq-measurements-retention-7d',
    to_char(scheduled_at, 'MI HH24') || ' * * *', 'select public.purge_old_data()');
end;
$$;

commit;
