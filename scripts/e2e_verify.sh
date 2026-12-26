#!/usr/bin/env bash
set -euo pipefail

ENGINE_URL="${ENGINE_URL:-http://127.0.0.1:8080}"
PROM_URL="${PROM_URL:-http://127.0.0.1:9090}"
GRAFANA_URL="${GRAFANA_URL:-http://127.0.0.1:3000}"

echo "[1/6] Checking engine health, readiness, and HTTP security headers..."
curl -sf "$ENGINE_URL/healthz" | grep -q '"status":"ok"'
curl -sf "$ENGINE_URL/readyz" | grep -q '"status":"ready"'
HEADERS="$(curl -sI "$ENGINE_URL/healthz")"
echo "$HEADERS" | grep -qi "X-Content-Type-Options: nosniff"
echo "$HEADERS" | grep -qi "X-Frame-Options: DENY"

echo "[2/6] Waiting for live ZeroMQ -> C++20 engine -> TimescaleDB telemetry ingestion..."
for i in $(seq 1 20); do
  DECODED="$(curl -sf "$ENGINE_URL/api/v1/status" | sed -n 's/.*"frames_decoded":\([0-9]*\).*/\1/p')"
  if [ "${DECODED:-0}" -ge 200 ]; then
    echo "Decoded frames reached: $DECODED"
    break
  fi
  sleep 2
done
curl -sf "$ENGINE_URL/api/v1/status"
echo ""
curl -sf "$ENGINE_URL/api/v1/channels" | grep -q 'eps_bus_voltage'
curl -sf "$ENGINE_URL/api/v1/anomalies?limit=10" | grep -q 'event_key'

echo "[3/6] Verifying Prometheus /metrics exposition and scrape target..."
METRICS="$(curl -sf "$ENGINE_URL/metrics")"
echo "$METRICS" | grep -q '^orbipulse_frames_decoded_total '
echo "$METRICS" | grep -q '^orbipulse_frame_processing_seconds_bucket'
sleep 6
curl -sf "$PROM_URL/api/v1/targets" | grep -q '"health":"up"'

echo "[4/6] Verifying TimescaleDB hypertables, rows, and idempotency..."
SAMPLES_COUNT="$(docker compose exec -T timescaledb psql -U "$ORBIPULSE_DB_ADMIN_USER" -d "$ORBIPULSE_DB_NAME" -tAc "SELECT COUNT(*) FROM telemetry_samples;")"
ANOM_COUNT="$(docker compose exec -T timescaledb psql -U "$ORBIPULSE_DB_ADMIN_USER" -d "$ORBIPULSE_DB_NAME" -tAc "SELECT COUNT(*) FROM telemetry_anomalies;")"
HYPERTABLE_COUNT="$(docker compose exec -T timescaledb psql -U "$ORBIPULSE_DB_ADMIN_USER" -d "$ORBIPULSE_DB_NAME" -tAc "SELECT COUNT(*) FROM timescaledb_information.hypertables WHERE hypertable_name IN ('telemetry_samples','telemetry_anomalies','packet_audit_events');")"
echo "TimescaleDB samples=$SAMPLES_COUNT anomalies=$ANOM_COUNT hypertables=$HYPERTABLE_COUNT"
[ "$SAMPLES_COUNT" -ge 100 ]
[ "$ANOM_COUNT" -ge 1 ]
[ "$HYPERTABLE_COUNT" -eq 3 ]

# Re-inserting an existing sample must insert 0 rows (ON CONFLICT DO NOTHING).
REPLAY_RESULT="$(docker compose exec -T timescaledb psql -v ON_ERROR_STOP=1 -U "$ORBIPULSE_DB_ADMIN_USER" -d "$ORBIPULSE_DB_NAME" -c \
  "INSERT INTO telemetry_samples (spacecraft_id, apid, seq_count, channel_id, value, quality_flags, observed_at)
   SELECT spacecraft_id, apid, seq_count, channel_id, value, quality_flags, observed_at
   FROM telemetry_samples LIMIT 5
   ON CONFLICT DO NOTHING;")"
echo "Idempotency replay result: $REPLAY_RESULT"
echo "$REPLAY_RESULT" | grep -q 'INSERT 0 0'

echo "[5/6] Verifying least-privilege orbipulse_ro role (SELECT ok, DELETE denied)..."
docker compose exec -T -e PGPASSWORD="$ORBIPULSE_DB_RO_PASSWORD" timescaledb \
  psql -v ON_ERROR_STOP=1 -U orbipulse_ro -d "$ORBIPULSE_DB_NAME" -c "SELECT COUNT(*) FROM telemetry_samples;"
if docker compose exec -T -e PGPASSWORD="$ORBIPULSE_DB_RO_PASSWORD" timescaledb \
  psql -v ON_ERROR_STOP=1 -U orbipulse_ro -d "$ORBIPULSE_DB_NAME" -c "DELETE FROM telemetry_samples;" >/dev/null 2>&1; then
  echo "ERROR: orbipulse_ro was unexpectedly allowed to DELETE!"
  exit 1
fi
echo "Confirmed: orbipulse_ro DELETE denied."

echo "[6/6] Checking Grafana health and Mission Control dashboard..."
curl -sf "$GRAFANA_URL/api/health" | grep -q '"database": "ok"'
curl -sf "$ENGINE_URL/" | grep -q 'OrbiPulse Mission Control'

echo "ALL E2E CHECKS PASSED."
