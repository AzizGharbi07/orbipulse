-- Enable TimescaleDB hypertables and 1-minute continuous aggregate rollup.
-- Run without --single-transaction because continuous aggregates cannot run inside one.

CREATE EXTENSION IF NOT EXISTS timescaledb;

SELECT create_hypertable(
    'telemetry_samples',
    'observed_at',
    if_not_exists => TRUE,
    migrate_data => TRUE
);

SELECT create_hypertable(
    'telemetry_anomalies',
    'detected_at',
    if_not_exists => TRUE,
    migrate_data => TRUE
);

SELECT create_hypertable(
    'packet_audit_events',
    'observed_at',
    if_not_exists => TRUE,
    migrate_data => TRUE
);

DO $$
BEGIN
    IF NOT EXISTS (
        SELECT 1 FROM timescaledb_information.continuous_aggregates
        WHERE view_name = 'telemetry_1m_rollup'
    ) THEN
        EXECUTE $sql$
            CREATE MATERIALIZED VIEW telemetry_1m_rollup
            WITH (timescaledb.continuous) AS
            SELECT
                time_bucket('1 minute', observed_at) AS bucket,
                spacecraft_id,
                channel_id,
                COUNT(*) AS sample_count,
                AVG(value) AS avg_value,
                MIN(value) AS min_value,
                MAX(value) AS max_value
            FROM telemetry_samples
            GROUP BY bucket, spacecraft_id, channel_id
            WITH NO DATA
        $sql$;
    END IF;
END
$$;
