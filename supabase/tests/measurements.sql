-- Run as the migration owner. The fixtures are rolled back.
begin;
do $$
begin
  perform set_config('iaq_test.device', 'iaq-test-' || pg_backend_pid(), true);
  perform set_config('iaq_test.ingest', encode(extensions.gen_random_bytes(24), 'hex'), true);
  perform set_config('iaq_test.export', encode(extensions.gen_random_bytes(24), 'hex'), true);
end;
$$;

insert into public.devices (device_code, room_name, ingest_key_hash, export_key_hash)
values (
  current_setting('iaq_test.device'), 'Phòng thử nghiệm',
  extensions.crypt(current_setting('iaq_test.ingest'), extensions.gen_salt('bf', 4)),
  extensions.crypt(current_setting('iaq_test.export'), extensions.gen_salt('bf', 4))
);

set local role anon;
do $$
declare
  device text := current_setting('iaq_test.device');
  ingest text := current_setting('iaq_test.ingest');
  export text := current_setting('iaq_test.export');
  samples jsonb := '[
    {"boot_id":"test-boot","uptime_s":60,"recorded_at":"2026-11-25T00:00:00Z","time_source":"ntp","co2_ppm":700,"co2_source":"sensor"},
    {"boot_id":"test-boot","uptime_s":120,"recorded_at":null}
  ]';
  result jsonb;
  cursor_id bigint;
begin
  begin
    perform public.ingest_measurements(device, export, samples);
    raise exception 'Wrong ingest key was accepted';
  exception when insufficient_privilege then null;
  end;
  begin
    perform public.export_measurements(device, ingest);
    raise exception 'Wrong export key was accepted';
  exception when insufficient_privilege then null;
  end;
  begin
    perform public.export_summary(device, ingest);
    raise exception 'Wrong summary key was accepted';
  exception when insufficient_privilege then null;
  end;
  begin
    perform public.ingest_measurements(device, ingest, to_jsonb(array_fill('{}'::jsonb, array[51])));
    raise exception 'Oversized batch was accepted';
  exception when invalid_parameter_value then null;
  end;
  begin
    perform 1 from public.devices;
    raise exception 'anon can select devices';
  exception when insufficient_privilege then null;
  end;
  begin
    perform 1 from public.measurements;
    raise exception 'anon can select measurements';
  exception when insufficient_privilege then null;
  end;

  if public.ingest_measurements(device, ingest, samples) <> 2
      or public.ingest_measurements(device, ingest, samples) <> 0 then
    raise exception 'Unexpected insert count or duplicate rows';
  end if;
  result := public.export_summary(device, export);
  if (result->>'count')::integer is distinct from 2
      or (result->>'without_recorded_at')::integer is distinct from 1 then
    raise exception 'Incorrect summary %', result;
  end if;
  result := public.export_measurements(device, export, null, null, 0, 1);
  if jsonb_array_length(result) <> 1 or result->0->>'co2_ppm' is distinct from '700' then
    raise exception 'Incorrect first page %', result;
  end if;
  cursor_id := (result->0->>'id')::bigint;
  result := public.export_measurements(device, export, null, null, cursor_id, 1);
  if jsonb_array_length(result) <> 1 or result->0->>'time_source' is distinct from 'received'
      or result->0->>'recorded_at' is not null or result->0->>'received_at' is null then
    raise exception 'Incorrect second page or fallback timestamp %', result;
  end if;
  if public.export_measurements(device, export, null, null, (result->0->>'id')::bigint, 1)
       is distinct from '[]'::jsonb then
    raise exception 'Unexpected rows after final cursor';
  end if;
  result := public.export_summary(device, export, '2026-11-25T00:00:00Z', '2026-11-25T00:00:01Z');
  if (result->>'count')::integer is distinct from 1 then
    raise exception 'Incorrect date filter %', result;
  end if;
  for batch in 0..99 loop
    select jsonb_agg(jsonb_build_object('boot_id', 'test-page-limit', 'uptime_s', n))
      into result from generate_series(batch * 50, batch * 50 + 49) n;
    if public.ingest_measurements(device, ingest, result) <> 50 then
      raise exception 'Incorrect batch insert count';
    end if;
  end loop;
  result := public.export_measurements(device, export, null, null, 0, 9000);
  if jsonb_array_length(result) <> 5000 then
    raise exception 'Export page cap was not enforced';
  end if;
end;
$$;
rollback;
