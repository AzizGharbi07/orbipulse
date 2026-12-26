#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "orbipulse/metrics/registry.hpp"

namespace orbipulse::http {

struct ServerConfig {
  uint16_t port{8080};
  std::string api_token;  // Optional bearer token for /api/v1/* endpoints
};

struct ServerCallbacks {
  std::function<bool()> is_ready;
  std::function<std::string(int)> get_anomalies_json;
  std::function<std::string()> get_sse_payload;
};

/// Minimal, hardened POSIX HTTP/1.1 server providing health probes, Prometheus metrics,
/// REST JSON APIs, Server-Sent Events (/api/v1/stream), and the Mission Control UI.
class HttpServer {
 public:
  HttpServer(ServerConfig config, const metrics::MetricsRegistry& metrics,
             ServerCallbacks callbacks);
  ~HttpServer();

  HttpServer(const HttpServer&) = delete;
  HttpServer& operator=(const HttpServer&) = delete;
  HttpServer(HttpServer&&) = delete;
  HttpServer& operator=(HttpServer&&) = delete;

  void start();
  void stop();

 private:
  void accept_loop();
  void handle_client(int client_fd);
  [[nodiscard]] bool authorized(const std::string& request) const noexcept;

  ServerConfig config_;
  const metrics::MetricsRegistry& metrics_;
  ServerCallbacks callbacks_;
  int listen_fd_{-1};
  std::atomic<bool> running_{false};
  std::thread accept_thread_;
};

}  // namespace orbipulse::http
