#include "orbipulse/io/timescale_sink.hpp"

#include <libpq-fe.h>

#include <array>
#include <iomanip>
#include <sstream>
#include <utility>

#include "orbipulse/logging/logger.hpp"

namespace orbipulse::io {

namespace {

std::string format_epoch_sec(uint64_t ts_us) {
  std::ostringstream oss;
  oss << std::fixed << std::setprecision(6) << (static_cast<double>(ts_us) / 1'000'000.0);
  return oss.str();
}

std::string format_double(double val) {
  std::ostringstream oss;
  oss << std::setprecision(10) << val;
  return oss.str();
}

bool exec_simple(PGconn* conn, const char* sql) {
  PGresult* res = PQexec(conn, sql);
  const bool ok = (res != nullptr) && (PQresultStatus(res) == PGRES_COMMAND_OK);
  if (res != nullptr) {
    PQclear(res);
  }
  return ok;
}

}  // namespace

TimescaleSink::TimescaleSink(std::string dsn) : dsn_(std::move(dsn)) {}

TimescaleSink::~TimescaleSink() {
  disconnect();
}

void TimescaleSink::disconnect() noexcept {
  if (conn_ != nullptr) {
    PQfinish(static_cast<PGconn*>(conn_));
    conn_ = nullptr;
  }
  prepared_ = false;
}

bool TimescaleSink::is_connected() const noexcept {
  return conn_ != nullptr && PQstatus(static_cast<const PGconn*>(conn_)) == CONNECTION_OK;
}

bool TimescaleSink::prepare_statements() {
  auto* conn = static_cast<PGconn*>(conn_);
  const char* sql_sample =
      "INSERT INTO telemetry_samples "
      "(spacecraft_id, apid, seq_count, channel_id, value, quality_flags, observed_at) "
      "VALUES ($1::int4, $2::int4, $3::int4, $4::int4, $5::float8, $6::int2, "
      "to_timestamp($7::float8)) "
      "ON CONFLICT DO NOTHING";

  const char* sql_anomaly =
      "INSERT INTO telemetry_anomalies "
      "(event_key, spacecraft_id, apid, seq_count, channel_id, rule, severity, value, score, "
      "threshold, message, detected_at) "
      "VALUES ($1::text, $2::int4, $3::int4, $4::int4, $5::int4, $6::text, $7::text, "
      "$8::float8, $9::float8, $10::float8, $11::text, to_timestamp($12::float8)) "
      "ON CONFLICT DO NOTHING";

  const char* sql_audit =
      "INSERT INTO packet_audit_events "
      "(event_type, spacecraft_id, apid, seq_count, detail_count, reason, observed_at) "
      "VALUES ($1::text, $2::int4, $3::int4, $4::int4, $5::int4, $6::text, "
      "to_timestamp($7::float8))";

  auto prep = [&](const char* name, const char* sql, int nparams) {
    PGresult* res = PQprepare(conn, name, sql, nparams, nullptr);
    const bool ok = (res != nullptr) && (PQresultStatus(res) == PGRES_COMMAND_OK);
    if (!ok) {
      logging::log_json("error", "timescale_sink",
                        std::string("PQprepare failed for ") + name + ": " +
                            PQerrorMessage(conn));
    }
    if (res != nullptr) {
      PQclear(res);
    }
    return ok;
  };

  prepared_ = prep("ins_sample", sql_sample, 7) && prep("ins_anomaly", sql_anomaly, 12) &&
              prep("ins_audit", sql_audit, 7);
  return prepared_;
}

bool TimescaleSink::ensure_connected() {
  if (is_connected()) {
    return prepared_ || prepare_statements();
  }
  disconnect();
  PGconn* conn = PQconnectdb(dsn_.c_str());
  if (conn == nullptr || PQstatus(conn) != CONNECTION_OK) {
    if (conn != nullptr) {
      logging::log_json("error", "timescale_sink",
                        std::string("TimescaleDB connect failed: ") + PQerrorMessage(conn));
      PQfinish(conn);
    }
    return false;
  }
  conn_ = conn;
  return prepare_statements();
}

bool TimescaleSink::write_batch(std::span<const pipeline::ProcessedItem> batch) {
  if (batch.empty()) {
    return true;
  }
  if (!ensure_connected()) {
    return false;
  }
  auto* conn = static_cast<PGconn*>(conn_);
  if (!exec_simple(conn, "BEGIN")) {
    disconnect();
    return false;
  }

  bool ok = true;
  for (const pipeline::ProcessedItem& item : batch) {
    if (!ok) {
      break;
    }
    if (item.has_packet) {
      const protocol::TelemetryPacket& pkt = item.packet;
      const std::string sc_s = std::to_string(pkt.spacecraft_id);
      const std::string apid_s = std::to_string(pkt.apid);
      const std::string seq_s = std::to_string(pkt.seq_count);
      const std::string ts_s = format_epoch_sec(pkt.timestamp_us);

      for (std::size_t i = 0; i < pkt.sample_count; ++i) {
        const protocol::TelemetrySample& s = pkt.samples[i];
        const std::string ch_s = std::to_string(s.channel_id);
        const std::string val_s = format_double(static_cast<double>(s.value));
        const std::string q_s = std::to_string(s.quality_flags);
        const std::array<const char*, 7> params{
            sc_s.c_str(), apid_s.c_str(), seq_s.c_str(), ch_s.c_str(),
            val_s.c_str(), q_s.c_str(), ts_s.c_str()};
        PGresult* res = PQexecPrepared(conn, "ins_sample", 7, params.data(), nullptr, nullptr, 0);
        if (res == nullptr || PQresultStatus(res) != PGRES_COMMAND_OK) {
          logging::log_json("error", "timescale_sink",
                            std::string("ins_sample failed: ") + PQerrorMessage(conn));
          ok = false;
        }
        if (res != nullptr) {
          PQclear(res);
        }
        if (!ok) {
          break;
        }
      }
    }

    for (const anomaly::AnomalyEvent& ev : item.anomalies) {
      if (!ok) {
        break;
      }
      const std::string sc_s = std::to_string(ev.spacecraft_id);
      const std::string apid_s = std::to_string(ev.apid);
      const std::string seq_s = std::to_string(ev.seq_count);
      const std::string ch_s = std::to_string(ev.channel_id);
      const std::string rule_s(anomaly::to_string(ev.rule));
      const std::string sev_s(anomaly::to_string(ev.severity));
      const std::string val_s = format_double(ev.value);
      const std::string score_s = format_double(ev.score);
      const std::string thr_s = format_double(ev.threshold);
      const std::string ts_s = format_epoch_sec(ev.detected_at_us);
      const std::array<const char*, 12> params{
          ev.event_key.c_str(), sc_s.c_str(),   apid_s.c_str(), seq_s.c_str(),
          ch_s.c_str(),         rule_s.c_str(), sev_s.c_str(),  val_s.c_str(),
          score_s.c_str(),      thr_s.c_str(),  ev.message.c_str(), ts_s.c_str()};
      PGresult* res = PQexecPrepared(conn, "ins_anomaly", 12, params.data(), nullptr, nullptr, 0);
      if (res == nullptr || PQresultStatus(res) != PGRES_COMMAND_OK) {
        logging::log_json("error", "timescale_sink",
                          std::string("ins_anomaly failed: ") + PQerrorMessage(conn));
        ok = false;
      }
      if (res != nullptr) {
        PQclear(res);
      }
    }

    for (const pipeline::AuditEvent& ae : item.audit_events) {
      if (!ok) {
        break;
      }
      const std::string type_s(pipeline::to_string(ae.type));
      const std::string sc_s = std::to_string(ae.spacecraft_id);
      const std::string apid_s = std::to_string(ae.apid);
      const std::string seq_s = std::to_string(ae.seq_count);
      const std::string det_s = std::to_string(ae.detail_count);
      const std::string ts_s = format_epoch_sec(ae.observed_at_us);
      const std::array<const char*, 7> params{type_s.c_str(), sc_s.c_str(), apid_s.c_str(),
                                              seq_s.c_str(),  det_s.c_str(), ae.reason.c_str(),
                                              ts_s.c_str()};
      PGresult* res = PQexecPrepared(conn, "ins_audit", 7, params.data(), nullptr, nullptr, 0);
      if (res == nullptr || PQresultStatus(res) != PGRES_COMMAND_OK) {
        logging::log_json("error", "timescale_sink",
                          std::string("ins_audit failed: ") + PQerrorMessage(conn));
        ok = false;
      }
      if (res != nullptr) {
        PQclear(res);
      }
    }
  }

  if (ok) {
    if (!exec_simple(conn, "COMMIT")) {
      exec_simple(conn, "ROLLBACK");
      disconnect();
      return false;
    }
    return true;
  }
  exec_simple(conn, "ROLLBACK");
  disconnect();
  return false;
}

TimescaleReader::TimescaleReader(std::string ro_dsn) : ro_dsn_(std::move(ro_dsn)) {}

TimescaleReader::~TimescaleReader() {
  disconnect();
}

void TimescaleReader::disconnect() noexcept {
  if (conn_ != nullptr) {
    PQfinish(static_cast<PGconn*>(conn_));
    conn_ = nullptr;
  }
}

bool TimescaleReader::ensure_connected() {
  if (conn_ != nullptr && PQstatus(static_cast<const PGconn*>(conn_)) == CONNECTION_OK) {
    return true;
  }
  disconnect();
  PGconn* conn = PQconnectdb(ro_dsn_.c_str());
  if (conn == nullptr || PQstatus(conn) != CONNECTION_OK) {
    if (conn != nullptr) {
      PQfinish(conn);
    }
    return false;
  }
  conn_ = conn;
  return true;
}

bool TimescaleReader::ping() {
  if (!ensure_connected()) {
    return false;
  }
  PGresult* res = PQexec(static_cast<PGconn*>(conn_), "SELECT 1");
  const bool ok = (res != nullptr) && (PQresultStatus(res) == PGRES_TUPLES_OK);
  if (res != nullptr) {
    PQclear(res);
  }
  return ok;
}

std::string TimescaleReader::recent_anomalies_json(int limit) {
  if (limit < 1) {
    limit = 1;
  }
  if (limit > 100) {
    limit = 100;
  }
  if (!ensure_connected()) {
    return "[]";
  }
  const std::string lim_s = std::to_string(limit);
  const std::array<const char*, 1> params{lim_s.c_str()};
  const char* sql =
      "SELECT COALESCE(json_agg(row_to_json(t)), '[]'::json)::text "
      "FROM ("
      "  SELECT event_key, spacecraft_id, apid, seq_count, channel_id, rule, severity, "
      "         value, score, threshold, message, detected_at "
      "  FROM telemetry_anomalies "
      "  ORDER BY detected_at DESC "
      "  LIMIT $1::int4"
      ") t";
  PGresult* res =
      PQexecParams(static_cast<PGconn*>(conn_), sql, 1, nullptr, params.data(), nullptr, nullptr, 0);
  if (res == nullptr || PQresultStatus(res) != PGRES_TUPLES_OK || PQntuples(res) == 0) {
    if (res != nullptr) {
      PQclear(res);
    }
    return "[]";
  }
  const char* text = PQgetvalue(res, 0, 0);
  std::string out = (text != nullptr) ? std::string(text) : "[]";
  PQclear(res);
  return out;
}

}  // namespace orbipulse::io
