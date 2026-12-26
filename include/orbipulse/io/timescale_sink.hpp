#pragma once

#include <cstdint>
#include <span>
#include <string>

#include "orbipulse/pipeline/engine.hpp"

namespace orbipulse::io {

/// RAII libpq TimescaleDB writer using prepared statements and idempotent ON CONFLICT inserts.
class TimescaleSink {
 public:
  explicit TimescaleSink(std::string dsn);
  ~TimescaleSink();

  TimescaleSink(const TimescaleSink&) = delete;
  TimescaleSink& operator=(const TimescaleSink&) = delete;
  TimescaleSink(TimescaleSink&&) = delete;
  TimescaleSink& operator=(TimescaleSink&&) = delete;

  bool ensure_connected();
  [[nodiscard]] bool is_connected() const noexcept;
  bool write_batch(std::span<const pipeline::ProcessedItem> batch);

 private:
  void disconnect() noexcept;
  bool prepare_statements();

  std::string dsn_;
  void* conn_{nullptr};
  bool prepared_{false};
};

/// Read-only TimescaleDB query helper using the least-privilege orbipulse_ro DSN.
class TimescaleReader {
 public:
  explicit TimescaleReader(std::string ro_dsn);
  ~TimescaleReader();

  TimescaleReader(const TimescaleReader&) = delete;
  TimescaleReader& operator=(const TimescaleReader&) = delete;
  TimescaleReader(TimescaleReader&&) = delete;
  TimescaleReader& operator=(TimescaleReader&&) = delete;

  bool ping();
  /// Returns recent anomalies encoded as a JSON array string.
  std::string recent_anomalies_json(int limit = 25);

 private:
  bool ensure_connected();
  void disconnect() noexcept;

  std::string ro_dsn_;
  void* conn_{nullptr};
};

}  // namespace orbipulse::io
