-- Retention policy for public.measurements; this file is not run automatically.
-- Enable pg_cron (if needed). Supabase projects may require this from the
-- Dashboard's Database > Extensions page or a postgres-role SQL session.
create extension if not exists pg_cron;

-- Schedule one daily cleanup. Re-running this script replaces only this job.
do $$
declare
  existing_job bigint;
begin
  select jobid into existing_job
  from cron.job
  where jobname = 'iaq-measurements-retention-7d';

  if existing_job is not null then
    perform cron.unschedule(existing_job);
  end if;

  perform cron.schedule(
    'iaq-measurements-retention-7d',
    '17 3 * * *',
    $job$delete from public.measurements where received_at < now() - interval '7 days'$job$
  );
end;
$$;

-- Check the schedule:
-- select jobid, jobname, schedule, command, active
-- from cron.job where jobname = 'iaq-measurements-retention-7d';
-- Check recent runs:
-- select * from cron.job_run_details
-- where jobid = (select jobid from cron.job
--                where jobname = 'iaq-measurements-retention-7d')
-- order by start_time desc limit 20;
-- Remove the schedule (does not run a cleanup):
-- select cron.unschedule('iaq-measurements-retention-7d');

-- Example only: replace <tên mới> and run manually to rename the room.
-- update public.devices
-- set room_name = '<tên mới>'
-- where device_code = 'IAQ-EDU-01';
