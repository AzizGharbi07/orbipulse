-- Provision least-privilege writer and read-only roles with runtime passwords.
-- Expected psql variables: -v writer_pw=... -v ro_pw=...

SELECT set_config('orbipulse.writer_pw', :'writer_pw', false);
SELECT set_config('orbipulse.ro_pw', :'ro_pw', false);

DO $$
DECLARE
    v_writer_pw text := current_setting('orbipulse.writer_pw');
    v_ro_pw text := current_setting('orbipulse.ro_pw');
BEGIN
    IF NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'orbipulse_writer') THEN
        EXECUTE format('CREATE ROLE orbipulse_writer LOGIN PASSWORD %L', v_writer_pw);
    ELSE
        EXECUTE format('ALTER ROLE orbipulse_writer WITH LOGIN PASSWORD %L', v_writer_pw);
    END IF;

    IF NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'orbipulse_ro') THEN
        EXECUTE format('CREATE ROLE orbipulse_ro LOGIN PASSWORD %L', v_ro_pw);
    ELSE
        EXECUTE format('ALTER ROLE orbipulse_ro WITH LOGIN PASSWORD %L', v_ro_pw);
    END IF;
END
$$;

GRANT CONNECT ON DATABASE orbipulse TO orbipulse_writer, orbipulse_ro;
GRANT USAGE ON SCHEMA public TO orbipulse_writer, orbipulse_ro;

REVOKE ALL PRIVILEGES ON ALL TABLES IN SCHEMA public FROM orbipulse_writer, orbipulse_ro;
REVOKE ALL PRIVILEGES ON ALL SEQUENCES IN SCHEMA public FROM orbipulse_writer, orbipulse_ro;

GRANT SELECT, INSERT ON TABLE telemetry_samples, telemetry_anomalies, packet_audit_events TO orbipulse_writer;
GRANT USAGE, SELECT ON ALL SEQUENCES IN SCHEMA public TO orbipulse_writer;

GRANT SELECT ON TABLE telemetry_samples, telemetry_anomalies, packet_audit_events, telemetry_1m_rollup TO orbipulse_ro;
