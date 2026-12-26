-- Core telemetry tables. Composite primary keys include the partitioning timestamp
-- so TimescaleDB hypertables enforce idempotent inserts cleanly across chunks.

CREATE TABLE IF NOT EXISTS telemetry_samples (
    spacecraft_id  INTEGER          NOT NULL,
    apid           INTEGER          NOT NULL,
    seq_count      INTEGER          NOT NULL,
    channel_id     INTEGER          NOT NULL,
    value          DOUBLE PRECISION NOT NULL,
    quality_flags  SMALLINT         NOT NULL DEFAULT 0,
    observed_at    TIMESTAMPTZ      NOT NULL,
    PRIMARY KEY (spacecraft_id, apid, seq_count, channel_id, observed_at)
);

CREATE INDEX IF NOT EXISTS idx_telemetry_samples_ch_time
    ON telemetry_samples (channel_id, observed_at DESC);

CREATE TABLE IF NOT EXISTS telemetry_anomalies (
    event_key      TEXT             NOT NULL,
    spacecraft_id  INTEGER          NOT NULL,
    apid           INTEGER          NOT NULL,
    seq_count      INTEGER          NOT NULL,
    channel_id     INTEGER          NOT NULL,
    rule           TEXT             NOT NULL,
    severity       TEXT             NOT NULL,
    value          DOUBLE PRECISION NOT NULL,
    score          DOUBLE PRECISION NOT NULL,
    threshold      DOUBLE PRECISION NOT NULL,
    message        TEXT             NOT NULL,
    detected_at    TIMESTAMPTZ      NOT NULL,
    PRIMARY KEY (event_key, detected_at)
);

CREATE INDEX IF NOT EXISTS idx_telemetry_anomalies_sc_sev_time
    ON telemetry_anomalies (spacecraft_id, severity, detected_at DESC);

CREATE TABLE IF NOT EXISTS packet_audit_events (
    id             BIGSERIAL,
    event_type     TEXT        NOT NULL,
    spacecraft_id  INTEGER     NOT NULL,
    apid           INTEGER     NOT NULL,
    seq_count      INTEGER     NOT NULL,
    detail_count   INTEGER     NOT NULL DEFAULT 1,
    reason         TEXT        NOT NULL,
    observed_at    TIMESTAMPTZ NOT NULL,
    PRIMARY KEY (id, observed_at)
);

CREATE INDEX IF NOT EXISTS idx_packet_audit_type_time
    ON packet_audit_events (event_type, observed_at DESC);
