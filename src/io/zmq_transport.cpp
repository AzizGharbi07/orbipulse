#include "orbipulse/io/zmq_transport.hpp"

#include <zmq.h>

#include <algorithm>
#include <cerrno>
#include <stdexcept>

namespace orbipulse::io {

ZmqPublisher::ZmqPublisher(const std::string& endpoint, bool bind, int send_hwm)
    : ctx_(zmq_ctx_new()) {
  if (ctx_ == nullptr) {
    throw std::runtime_error("zmq_ctx_new failed");
  }
  socket_ = zmq_socket(ctx_, ZMQ_PUB);
  if (socket_ == nullptr) {
    zmq_ctx_term(ctx_);
    ctx_ = nullptr;
    throw std::runtime_error("zmq_socket(ZMQ_PUB) failed");
  }
  zmq_setsockopt(socket_, ZMQ_SNDHWM, &send_hwm, sizeof(send_hwm));
  const int linger = 100;
  zmq_setsockopt(socket_, ZMQ_LINGER, &linger, sizeof(linger));

  const int rc = bind ? zmq_bind(socket_, endpoint.c_str())
                      : zmq_connect(socket_, endpoint.c_str());
  if (rc != 0) {
    zmq_close(socket_);
    zmq_ctx_term(ctx_);
    socket_ = nullptr;
    ctx_ = nullptr;
    throw std::runtime_error("ZMQ PUB bind/connect failed for " + endpoint);
  }
}

ZmqPublisher::~ZmqPublisher() {
  if (socket_ != nullptr) {
    zmq_close(socket_);
  }
  if (ctx_ != nullptr) {
    zmq_ctx_term(ctx_);
  }
}

bool ZmqPublisher::send(std::span<const std::byte> frame) {
  if (socket_ == nullptr || frame.empty()) {
    return false;
  }
  const int rc = zmq_send(socket_, frame.data(), frame.size(), ZMQ_DONTWAIT);
  return rc == static_cast<int>(frame.size());
}

ZmqSubscriber::ZmqSubscriber(const std::string& endpoint, bool connect, int recv_hwm,
                             int recv_timeout_ms)
    : ctx_(zmq_ctx_new()) {
  if (ctx_ == nullptr) {
    throw std::runtime_error("zmq_ctx_new failed");
  }
  socket_ = zmq_socket(ctx_, ZMQ_SUB);
  if (socket_ == nullptr) {
    zmq_ctx_term(ctx_);
    ctx_ = nullptr;
    throw std::runtime_error("zmq_socket(ZMQ_SUB) failed");
  }
  zmq_setsockopt(socket_, ZMQ_RCVHWM, &recv_hwm, sizeof(recv_hwm));
  zmq_setsockopt(socket_, ZMQ_RCVTIMEO, &recv_timeout_ms, sizeof(recv_timeout_ms));
  zmq_setsockopt(socket_, ZMQ_SUBSCRIBE, "", 0);
  const int linger = 0;
  zmq_setsockopt(socket_, ZMQ_LINGER, &linger, sizeof(linger));

  const int rc = connect ? zmq_connect(socket_, endpoint.c_str())
                         : zmq_bind(socket_, endpoint.c_str());
  if (rc != 0) {
    zmq_close(socket_);
    zmq_ctx_term(ctx_);
    socket_ = nullptr;
    ctx_ = nullptr;
    throw std::runtime_error("ZMQ SUB connect/bind failed for " + endpoint);
  }
}

ZmqSubscriber::~ZmqSubscriber() {
  if (socket_ != nullptr) {
    zmq_close(socket_);
  }
  if (ctx_ != nullptr) {
    zmq_ctx_term(ctx_);
  }
}

bool ZmqSubscriber::recv(std::vector<std::byte>& out_buffer) {
  if (socket_ == nullptr) {
    return false;
  }
  zmq_msg_t msg;
  if (zmq_msg_init(&msg) != 0) {
    return false;
  }
  const int rc = zmq_msg_recv(&msg, socket_, 0);
  if (rc < 0) {
    zmq_msg_close(&msg);
    return false;
  }
  const auto msg_size = zmq_msg_size(&msg);
  out_buffer.resize(msg_size);
  if (msg_size > 0U) {
    const auto* src = static_cast<const std::byte*>(zmq_msg_data(&msg));
    std::copy_n(src, msg_size, out_buffer.begin());
  }
  zmq_msg_close(&msg);
  return true;
}

}  // namespace orbipulse::io
