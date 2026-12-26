#include <atomic>
#include <csignal>
#include <cstdlib>
#include <string>
#include <vector>

#include "orbipulse/http/server.hpp"
#include "orbipulse/io/timescale_sink.hpp"
#include "orbipulse/io/zmq_transport.hpp"
#include "orbipulse/logging/logger.hpp"
#include "orbipulse/pipeline/engine.hpp"

namespace {

std::atomic<bool> g_shutdown{false};

void signal_handler(int /*signum*/) {
  g_shutdown.store(true, std::memory_order_release);
}

std::string env_or(const char* name, const char* fallback) {
  const char* val = std::getenv(name);
  return (val != nullptr && val[0] != '\0') ? std::string(val) : std::string(fallback);
}

int env_int_or(const char* name, int fallback) {
  const char* val = std::getenv(name);
  if (val == nullptr || val[0] == '\0') {
    return fallback;
  }
  const int parsed = std::atoi(val);
  return parsed > 0 ? parsed : fallback;
}

}  // namespace

int main() {
  std::signal(SIGINT, signal_handler);
  std::signal(SIGTERM, signal_handler);

  const std::string zmq_endpoint = env_or("ORBIPULSE_ZMQ_ENDPOINT", "tcp://0.0.0.0:5555");
  const bool zmq_connect = env_or("ORBIPULSE_ZMQ_MODE", "bind") == "connect";
  const std::string db_dsn = env_or("ORBIPULSE_DB_DSN", "");
  const std::string ro_dsn = env_or("ORBIPULSE_RO_DSN", db_dsn.c_str());
  const auto http_port = static_cast<uint16_t>(env_int_or("ORBIPULSE_HTTP_PORT", 8080));
  const std::string api_token = env_or("ORBIPULSE_API_TOKEN", "");
  const auto workers = static_cast<std::size_t>(env_int_or("ORBIPULSE_WORKERS", 4));

  orbipulse::io::TimescaleSink sink(db_dsn);
  orbipulse::io::TimescaleReader reader(ro_dsn);
  if (!db_dsn.empty()) {
    sink.ensure_connected();
  }

  orbipulse::pipeline::EngineConfig eng_cfg{};
  eng_cfg.worker_count = workers;
  eng_cfg.sink_batch_size = 256;
  eng_cfg.sink_flush_ms = 200;

  orbipulse::pipeline::TelemetryEngine engine(
      eng_cfg, [&](std::span<const orbipulse::pipeline::ProcessedItem> batch) {
        if (db_dsn.empty()) {
          return true;
        }
        return sink.write_batch(batch);
      });
  engine.start();

  orbipulse::http::ServerCallbacks callbacks{};
  callbacks.is_ready = [&]() { return db_dsn.empty() || reader.ping(); };
  callbacks.get_anomalies_json = [&](int limit) {
    return ro_dsn.empty() ? std::string("[]") : reader.recent_anomalies_json(limit);
  };

  orbipulse::http::HttpServer http_server(
      orbipulse::http::ServerConfig{.port = http_port, .api_token = api_token}, engine.metrics(),
      std::move(callbacks));
  http_server.start();

  orbipulse::logging::log_json("info", "engine",
                               "Subscribing to ZeroMQ endpoint " + zmq_endpoint);
  orbipulse::io::ZmqSubscriber subscriber(zmq_endpoint, zmq_connect);

  std::vector<std::byte> frame_buf;
  while (!g_shutdown.load(std::memory_order_acquire)) {
    if (subscriber.recv(frame_buf)) {
      engine.submit(frame_buf);
    }
  }

  orbipulse::logging::log_json("info", "engine", "Shutdown signal received; draining pipeline");
  http_server.stop();
  engine.flush_and_wait();
  engine.stop();
  return 0;
}
