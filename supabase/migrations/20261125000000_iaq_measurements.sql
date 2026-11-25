begin;

create schema if not exists extensions;
create extension if not exists pgcrypto with schema extensions;

create table public.devices (
  id bigint generated always as identity primary key,
  device_code text not null unique check (device_code ~ '^[A-Za-z0-9_-]{1,64}$'),
  room_name text not null,
  ingest_key_hash text not null check (ingest_key_hash ~ '^\$2a\$[0-9]{2}\$[./A-Za-z0-9]{53}$'),
  export_key_hash text not null check (export_key_hash ~ '^\$2a\$[0-9]{2}\$[./A-Za-z0-9]{53}$')
);

create table public.measurements (
  id bigint generated always as identity primary key,
  device_id bigint not null references public.devices (id),
  boot_id text not null check (boot_id ~ '^[A-Za-z0-9_-]{1,64}$'),
  uptime_s bigint not null check (uptime_s between 0 and 4294967295),
  recorded_at timestamptz,
  received_at timestamptz not null default now(),
  time_source text not null check (time_source in ('ntp', 'estimated', 'received')),
  co2_ppm integer,
  co2_source text not null check (co2_source in ('sensor', 'estimated', 'unavailable')),
  pm1_0 integer,
  pm2_5 integer,
  pm10 integer,
  aqi integer,
  temperature_c numeric(6, 1),
  humidity_pct numeric(6, 1),
  tvoc_ppb integer,
  eco2_ppm integer,
  check ((recorded_at is null) = (time_source = 'received')),
  check (recorded_at is null or isfinite(recorded_at)),
  unique (device_id, boot_id, uptime_s)
);

create index measurements_device_id_id on public.measurements (device_id, id);
create index measurements_device_time on public.measurements
  (device_id, (coalesce(recorded_at, received_at)));

alter table public.devices enable row level security;
alter table public.measurements enable row level security;
revoke all on public.devices, public.measurements from public, anon, authenticated;
revoke all on sequence public.devices_id_seq, public.measurements_id_seq
  from public, anon, authenticated;

create function public.ingest_measurements(device_code text, ingest_key text, rows jsonb)
returns integer
language plpgsql security definer set search_path = ''
as $$
declare
  target_id bigint;
  key_hash text;
  inserted integer;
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

  -- Serialize inserts for each device so cursors follow commit order.
  perform 1 from public.devices d
  where d.id = target_id and d.ingest_key_hash = key_hash
  for no key update;
  if not found then
    raise insufficient_privilege using message = 'Invalid device credentials';
  end if;
  insert into public.measurements (
    device_id, boot_id, uptime_s, recorded_at, time_source, co2_ppm, co2_source,
    pm1_0, pm2_5, pm10, aqi, temperature_c, humidity_pct, tvoc_ppb, eco2_ppm
  )
  select target_id, r.boot_id, r.uptime_s, r.recorded_at,
    case when r.recorded_at is null then 'received' else r.time_source end,
    r.co2_ppm, coalesce(r.co2_source, 'unavailable'),
    r.pm1_0, r.pm2_5, r.pm10, r.aqi, r.temperature_c, r.humidity_pct, r.tvoc_ppb, r.eco2_ppm
  from jsonb_to_recordset($3) as r (
    boot_id text, uptime_s bigint, recorded_at timestamptz, time_source text,
    co2_ppm integer, co2_source text, pm1_0 integer, pm2_5 integer, pm10 integer,
    aqi integer, temperature_c numeric, humidity_pct numeric, tvoc_ppb integer, eco2_ppm integer
  )
  on conflict (device_id, boot_id, uptime_s) do nothing;

  get diagnostics inserted = row_count;
  return inserted;
end;
$$;

create function public.export_measurements(
  device_code text, export_key text, "from" timestamptz default null,
  "to" timestamptz default null, after_id bigint default 0, "limit" integer default 1000
)
returns jsonb
language plpgsql stable security definer set search_path = ''
as $$
declare
  target_id bigint;
  key_hash text;
  page jsonb;
begin
  select d.id, d.export_key_hash into target_id, key_hash
  from public.devices d where d.device_code = $1;
  if key_hash is null or $2 is null or $2 !~ '^[A-Za-z0-9_-]{32,64}$'
     or extensions.crypt($2, key_hash) is distinct from key_hash then
    raise insufficient_privilege using message = 'Invalid device credentials';
  end if;
  if $3 > $4 then
    raise invalid_parameter_value using message = 'Invalid date range';
  end if;

  -- Scalar JSON keeps the requested page independent of PostgREST's row limit.
  select coalesce(jsonb_agg(
    to_jsonb(m) || jsonb_build_object('id', m.id::text, 'device_id', m.device_id::text)
    order by m.id
  ), '[]'::jsonb) into page
  from (
    select x.* from public.measurements x
    where x.device_id = target_id and x.id > greatest(0, coalesce($5, 0))
      and ($3 is null or coalesce(x.recorded_at, x.received_at) >= $3)
      and ($4 is null or coalesce(x.recorded_at, x.received_at) < $4)
    order by x.id
    limit least(5000, greatest(1, coalesce($6, 1000)))
  ) m;
  return page;
end;
$$;

create function public.export_summary(
  device_code text, export_key text, "from" timestamptz default null, "to" timestamptz default null
)
returns jsonb
language plpgsql stable security definer set search_path = ''
as $$
declare
  target_id bigint;
  key_hash text;
  summary jsonb;
begin
  select d.id, d.export_key_hash into target_id, key_hash
  from public.devices d where d.device_code = $1;
  if key_hash is null or $2 is null or $2 !~ '^[A-Za-z0-9_-]{32,64}$'
     or extensions.crypt($2, key_hash) is distinct from key_hash then
    raise insufficient_privilege using message = 'Invalid device credentials';
  end if;
  if $3 > $4 then
    raise invalid_parameter_value using message = 'Invalid date range';
  end if;

  select jsonb_build_object(
    'count', count(*), 'first_at', min(coalesce(m.recorded_at, m.received_at)),
    'last_at', max(coalesce(m.recorded_at, m.received_at)), 'last_id', max(m.id)::text,
    'without_recorded_at', count(*) filter (where m.recorded_at is null)
  ) into summary
  from public.measurements m
  where m.device_id = target_id
    and ($3 is null or coalesce(m.recorded_at, m.received_at) >= $3)
    and ($4 is null or coalesce(m.recorded_at, m.received_at) < $4);
  return summary;
end;
$$;

revoke all on function public.ingest_measurements(text, text, jsonb)
  from public, anon, authenticated;
revoke all on function public.export_measurements(text, text, timestamptz, timestamptz, bigint, integer)
  from public, anon, authenticated;
revoke all on function public.export_summary(text, text, timestamptz, timestamptz)
  from public, anon, authenticated;
grant execute on function public.ingest_measurements(text, text, jsonb) to anon;
grant execute on function public.export_measurements(text, text, timestamptz, timestamptz, bigint, integer) to anon;
grant execute on function public.export_summary(text, text, timestamptz, timestamptz) to anon;

commit;

-- Optional retention if pg_cron is enabled (disabled by default).
-- select cron.schedule('iaq-delete-old', '0 3 * * *', $job$
--   delete from public.measurements where received_at < now() - interval '365 days'
-- $job$);
