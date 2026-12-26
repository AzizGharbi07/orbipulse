#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace orbipulse::io {

/// RAII ZeroMQ PUB wrapper for simulator frame streaming.
class ZmqPublisher {
 public:
  explicit ZmqPublisher(const std::string& endpoint, bool bind = true, int send_hwm = 8192);
  ~ZmqPublisher();

  ZmqPublisher(const ZmqPublisher&) = delete;
  ZmqPublisher& operator=(const ZmqPublisher&) = delete;
  ZmqPublisher(ZmqPublisher&&) = delete;
  ZmqPublisher& operator=(ZmqPublisher&&) = delete;

  bool send(std::span<const std::byte> frame);

 private:
  void* ctx_{nullptr};
  void* socket_{nullptr};
};

/// RAII ZeroMQ SUB wrapper with bounded receive timeout for clean shutdown.
class ZmqSubscriber {
 public:
  explicit ZmqSubscriber(const std::string& endpoint, bool connect = true, int recv_hwm = 16384,
                         int recv_timeout_ms = 200);
  ~ZmqSubscriber();

  ZmqSubscriber(const ZmqSubscriber&) = delete;
  ZmqSubscriber& operator=(const ZmqSubscriber&) = delete;
  ZmqSubscriber(ZmqSubscriber&&) = delete;
  ZmqSubscriber& operator=(ZmqSubscriber&&) = delete;

  /// Returns true when a frame was received into out_buffer; false on timeout/EAGAIN.
  bool recv(std::vector<std::byte>& out_buffer);

 private:
  void* ctx_{nullptr};
  void* socket_{nullptr};
};

}  // namespace orbipulse::io
