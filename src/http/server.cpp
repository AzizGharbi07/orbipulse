#include "orbipulse/http/server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <sstream>
#include <utility>

#include "orbipulse/anomaly/channel_catalog.hpp"
#include "orbipulse/logging/logger.hpp"
#include "orbipulse/version.hpp"

namespace orbipulse::http {

namespace {

constexpr std::size_t kMaxRequestBytes = 4096;

bool constant_time_equals(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  unsigned char diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    diff = static_cast<unsigned char>(
        diff | static_cast<unsigned char>(a[i] ^ b[i]));
  }
  return diff == 0U;
}

bool send_all(int fd, std::string_view data) noexcept {
  std::size_t sent = 0;
  while (sent < data.size()) {
    const ssize_t n = send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
    if (n <= 0) {
      return false;
    }
    sent += static_cast<std::size_t>(n);
  }
  return true;
}

std::string build_response(int status, std::string_view status_text, std::string_view content_type,
                           std::string_view body) {
  std::ostringstream oss;
  oss << "HTTP/1.1 " << status << ' ' << status_text << "\r\n"
      << "Content-Type: " << content_type << "\r\n"
      << "Content-Length: " << body.size() << "\r\n"
      << "Connection: close\r\n"
      << "X-Content-Type-Options: nosniff\r\n"
      << "X-Frame-Options: DENY\r\n"
      << "Cache-Control: no-store\r\n"
      << "\r\n"
      << body;
  return oss.str();
}

std::string render_status_json(const metrics::MetricsRegistry& metrics) {
  const auto s = metrics.snapshot();
  std::ostringstream oss;
  oss << "{\"version\":\"" << version_string() << "\""
      << ",\"frames_received\":" << s.frames_received
      << ",\"frames_decoded\":" << s.frames_decoded
      << ",\"frames_invalid\":" << s.frames_invalid
      << ",\"frames_crc_error\":" << s.frames_crc_error
      << ",\"seq_gaps\":" << s.seq_gaps
      << ",\"seq_duplicates\":" << s.seq_duplicates
      << ",\"seq_out_of_order\":" << s.seq_out_of_order
      << ",\"samples_processed\":" << s.samples_processed
      << ",\"anomalies_total\":" << s.anomalies_total
      << ",\"anomalies_critical\":" << s.anomalies_critical
      << ",\"ring_drops_ingest\":" << s.ring_drops_ingest
      << ",\"ring_drops_output\":" << s.ring_drops_output
      << ",\"sink_batches\":" << s.sink_batches
      << ",\"sink_errors\":" << s.sink_errors << "}";
  return oss.str();
}

std::string render_channels_json() {
  std::ostringstream oss;
  oss << "[";
  bool first = true;
  for (const auto& ch : anomaly::default_channels()) {
    if (!first) {
      oss << ",";
    }
    first = false;
    oss << "{\"channel_id\":" << ch.channel_id << ",\"apid\":" << ch.apid
        << ",\"name\":\"" << ch.name << "\",\"unit\":\"" << ch.unit
        << "\",\"min_limit\":" << ch.min_limit << ",\"max_limit\":" << ch.max_limit
        << ",\"max_slew_rate\":" << ch.max_slew_rate << "}";
  }
  oss << "]";
  return oss.str();
}

int parse_limit_query(std::string_view target) noexcept {
  const auto pos = target.find("limit=");
  if (pos == std::string_view::npos) {
    return 25;
  }
  int val = 0;
  std::size_t idx = pos + 6U;
  while (idx < target.size() && target[idx] >= '0' && target[idx] <= '9') {
    val = (val * 10) + (target[idx] - '0');
    if (val > 100) {
      return 100;
    }
    ++idx;
  }
  return (val >= 1) ? val : 25;
}

std::string_view mission_control_html() noexcept {
  return R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>OrbiPulse — Mission Control</title>
<style>
  body { font-family: system-ui, -apple-system, sans-serif; background:#0b1020; color:#e6ecff; margin:0; padding:24px; }
  h1 { margin:0 0 6px; font-size:24px; } .sub { color:#8fa3cf; margin-bottom:20px; font-size:14px; }
  .grid { display:grid; grid-template-columns:repeat(auto-fit,minmax(170px,1fr)); gap:12px; margin-bottom:20px; }
  .card { background:#131b33; border:1px solid #243159; border-radius:10px; padding:14px; }
  .label { color:#8fa3cf; font-size:12px; text-transform:uppercase; } .val { font-size:24px; font-weight:700; margin-top:4px; }
  .crit { color:#ff6b6b; } .ok { color:#4ade80; }
  table { width:100%; border-collapse:collapse; background:#131b33; border:1px solid #243159; border-radius:10px; overflow:hidden; }
  th, td { padding:10px 12px; text-align:left; border-bottom:1px solid #1f2b4d; font-size:13px; }
  th { background:#0f162a; color:#8fa3cf; }
</style>
</head>
<body>
<h1>OrbiPulse Mission Control</h1>
<div class="sub">Real-time CCSDS 133.0-B-2 telemetry stream processor &bull; ESOC-SAT-1 / EUMET-MET-2</div>
<div class="grid">
  <div class="card"><div class="label">Frames Decoded</div><div class="val ok" id="decoded">0</div></div>
  <div class="card"><div class="label">CRC Rejected</div><div class="val" id="crc">0</div></div>
  <div class="card"><div class="label">Seq Gaps / Dup</div><div class="val" id="seq">0 / 0</div></div>
  <div class="card"><div class="label">Anomalies (Crit)</div><div class="val crit" id="anom">0 (0)</div></div>
  <div class="card"><div class="label">Ring Drops</div><div class="val" id="drops">0</div></div>
</div>
<table><thead><tr><th>Time</th><th>SC/APID</th><th>Channel</th><th>Rule</th><th>Severity</th><th>Value</th></tr></thead>
<tbody id="rows"><tr><td colspan="6">Waiting for telemetry anomalies...</td></tr></tbody></table>
<script>
const es = new EventSource('/api/v1/stream');
es.onmessage = (e) => {
  const s = JSON.parse(e.data);
  document.getElementById('decoded').textContent = s.frames_decoded;
  document.getElementById('crc').textContent = s.frames_crc_error;
  document.getElementById('seq').textContent = `${s.seq_gaps} / ${s.seq_duplicates}`;
  document.getElementById('anom').textContent = `${s.anomalies_total} (${s.anomalies_critical})`;
  document.getElementById('drops').textContent = s.ring_drops_ingest + s.ring_drops_output;
};
async function loadAnomalies() {
  const res = await fetch('/api/v1/anomalies?limit=15');
  if (!res.ok) return;
  const data = await res.json();
  const tbody = document.getElementById('rows');
  if (!data.length) return;
  tbody.innerHTML = data.map(a => `<tr><td>${a.detected_at}</td><td>0x${a.spacecraft_id.toString(16)} / 0x${a.apid.toString(16)}</td><td>${a.channel_id}</td><td>${a.rule}</td><td class="${a.severity==='CRITICAL'?'crit':''}">${a.severity}</td><td>${Number(a.value).toFixed(2)}</td></tr>`).join('');
}
loadAnomalies(); setInterval(loadAnomalies, 2000);
</script>
</body></html>)HTML";
}

}  // namespace

HttpServer::HttpServer(ServerConfig config, const metrics::MetricsRegistry& metrics,
                       ServerCallbacks callbacks)
    : config_(std::move(config)), metrics_(metrics), callbacks_(std::move(callbacks)) {}

HttpServer::~HttpServer() {
  stop();
}

void HttpServer::start() {
  if (running_.exchange(true)) {
    return;
  }
  listen_fd_ = socket(AF_INET, SOCK_STREAM, 0);
  if (listen_fd_ < 0) {
    running_.store(false);
    logging::log_json("error", "http", "socket() failed");
    return;
  }
  const int reuse = 1;
  setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(config_.port);

  if (bind(listen_fd_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
      listen(listen_fd_, 32) != 0) {
    close(listen_fd_);
    listen_fd_ = -1;
    running_.store(false);
    logging::log_json("error", "http", "bind/listen failed");
    return;
  }

  accept_thread_ = std::thread([this]() { accept_loop(); });
  logging::log_json("info", "http", "HTTP/SSE server listening on port " + std::to_string(config_.port));
}

void HttpServer::stop() {
  if (!running_.exchange(false)) {
    return;
  }
  if (listen_fd_ >= 0) {
    shutdown(listen_fd_, SHUT_RDWR);
    close(listen_fd_);
    listen_fd_ = -1;
  }
  if (accept_thread_.joinable()) {
    accept_thread_.join();
  }
}

bool HttpServer::authorized(const std::string& request) const noexcept {
  if (config_.api_token.empty()) {
    return true;
  }
  const std::string_view req(request);
  const auto auth_pos = req.find("\r\nAuthorization: Bearer ");
  if (auth_pos == std::string_view::npos) {
    return false;
  }
  const std::size_t tok_start = auth_pos + 24U;
  const auto tok_end = req.find("\r\n", tok_start);
  if (tok_end == std::string_view::npos) {
    return false;
  }
  return constant_time_equals(req.substr(tok_start, tok_end - tok_start), config_.api_token);
}

void HttpServer::accept_loop() {
  while (running_.load(std::memory_order_acquire)) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(listen_fd_, &fds);
    timeval tv{.tv_sec = 0, .tv_usec = 200000};
    const int ready = select(listen_fd_ + 1, &fds, nullptr, nullptr, &tv);
    if (ready <= 0) {
      continue;
    }
    const int client_fd = accept(listen_fd_, nullptr, nullptr);
    if (client_fd < 0) {
      continue;
    }
    std::thread([this, client_fd]() { handle_client(client_fd); }).detach();
  }
}

void HttpServer::handle_client(int client_fd) {
  timeval io_tv{.tv_sec = 5, .tv_usec = 0};
  setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &io_tv, sizeof(io_tv));
  setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &io_tv, sizeof(io_tv));

  std::array<char, kMaxRequestBytes> buf{};
  const ssize_t nread = recv(client_fd, buf.data(), buf.size() - 1U, 0);
  if (nread <= 0) {
    close(client_fd);
    return;
  }

  const std::string request(buf.data(), static_cast<std::size_t>(nread));
  const auto line_end = request.find("\r\n");
  if (line_end == std::string::npos) {
    send_all(client_fd, build_response(400, "Bad Request", "text/plain", "malformed request\n"));
    close(client_fd);
    return;
  }

  std::istringstream line(request.substr(0, line_end));
  std::string method;
  std::string target;
  line >> method >> target;
  if (method != "GET") {
    send_all(client_fd,
             build_response(405, "Method Not Allowed", "text/plain", "method not allowed\n"));
    close(client_fd);
    return;
  }

  const auto qpos = target.find('?');
  const std::string_view path =
      (qpos == std::string::npos) ? std::string_view(target) : std::string_view(target).substr(0, qpos);

  if (path == "/healthz") {
    send_all(client_fd, build_response(200, "OK", "application/json", "{\"status\":\"ok\"}"));
  } else if (path == "/readyz") {
    const bool ready = !callbacks_.is_ready || callbacks_.is_ready();
    if (ready) {
      send_all(client_fd, build_response(200, "OK", "application/json", "{\"status\":\"ready\"}"));
    } else {
      send_all(client_fd, build_response(503, "Service Unavailable", "application/json",
                                         "{\"status\":\"not_ready\"}"));
    }
  } else if (path == "/metrics") {
    const std::string body = metrics_.render_prometheus();
    send_all(client_fd, build_response(200, "OK", "text/plain; version=0.0.4", body));
  } else if (path == "/" || path == "/index.html") {
    send_all(client_fd, build_response(200, "OK", "text/html; charset=utf-8", mission_control_html()));
  } else if (path.starts_with("/api/v1/")) {
    if (!authorized(request)) {
      send_all(client_fd,
               build_response(401, "Unauthorized", "application/json", "{\"error\":\"unauthorized\"}"));
    } else if (path == "/api/v1/status") {
      send_all(client_fd, build_response(200, "OK", "application/json", render_status_json(metrics_)));
    } else if (path == "/api/v1/channels") {
      send_all(client_fd, build_response(200, "OK", "application/json", render_channels_json()));
    } else if (path == "/api/v1/anomalies") {
      const int limit = parse_limit_query(target);
      const std::string body =
          callbacks_.get_anomalies_json ? callbacks_.get_anomalies_json(limit) : "[]";
      send_all(client_fd, build_response(200, "OK", "application/json", body));
    } else if (path == "/api/v1/stream") {
      const std::string_view headers =
          "HTTP/1.1 200 OK\r\n"
          "Content-Type: text/event-stream\r\n"
          "Cache-Control: no-cache\r\n"
          "Connection: keep-alive\r\n"
          "X-Content-Type-Options: nosniff\r\n\r\n";
      if (send_all(client_fd, headers)) {
        for (int i = 0; i < 60 && running_.load(std::memory_order_acquire); ++i) {
          const std::string payload =
              callbacks_.get_sse_payload ? callbacks_.get_sse_payload() : render_status_json(metrics_);
          const std::string msg = "data: " + payload + "\n\n";
          if (!send_all(client_fd, msg)) {
            break;
          }
          std::this_thread::sleep_for(std::chrono::seconds(1));
        }
      }
    } else {
      send_all(client_fd,
               build_response(404, "Not Found", "application/json", "{\"error\":\"not_found\"}"));
    }
  } else {
    send_all(client_fd,
             build_response(404, "Not Found", "application/json", "{\"error\":\"not_found\"}"));
  }

  close(client_fd);
}

}  // namespace orbipulse::http
