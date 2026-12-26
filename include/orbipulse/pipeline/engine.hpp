#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "orbipulse/anomaly/detector.hpp"
#include "orbipulse/lockfree/spsc_ring_buffer.hpp"
#include "orbipulse/metrics/registry.hpp"
#include "orbipulse/protocol/ccsds.hpp"
#include "orbipulse/protocol/sequence_tracker.hpp"

namespace orbipulse::pipeline {

struct RawFrame {
  std::array<std::byte, protocol::kMaxFrameSize> bytes{};
  std::size_t size{0};
  uint64_t ingested_at_ns{0};
};

enum class AuditEventType : uint8_t {
  DecodeError,
  SequenceGap,
  SequenceDuplicate,
  SequenceOutOfOrder,
  SequenceStale,
};

std::string_view to_string(AuditEventType type) noexcept;

struct AuditEvent {
  AuditEventType type{AuditEventType::DecodeError};
  uint16_t spacecraft_id{0};
  uint16_t apid{0};
  uint16_t seq_count{0};
  uint16_t detail_count{0};
  uint64_t observed_at_us{0};
  std::string reason;
};

struct ProcessedItem {
  bool has_packet{false};
  protocol::TelemetryPacket packet{};
  std::vector<anomaly::AnomalyEvent> anomalies{};
  std::vector<AuditEvent> audit_events{};
};

using SinkCallback = std::function<bool(std::span<const ProcessedItem>)>;

struct EngineConfig {
  std::size_t worker_count{0};  // 0 => min(4, max(1, hardware_concurrency))
  std::size_t sink_batch_size{256};
  uint32_t sink_flush_ms{100};
  anomaly::DetectorConfig detector_config{};
};

/// Multi-threaded sharded telemetry engine backed by per-worker lock-free SPSC ring buffers.
/// Frames for the same (spacecraft_id, apid) always map to the same worker shard, eliminating
/// contention on sequence trackers and rolling anomaly state.
class TelemetryEngine {
 public:
  explicit TelemetryEngine(EngineConfig config = {}, SinkCallback sink_cb = {});
  ~TelemetryEngine();

  TelemetryEngine(const TelemetryEngine&) = delete;
  TelemetryEngine& operator=(const TelemetryEngine&) = delete;
  TelemetryEngine(TelemetryEngine&&) = delete;
  TelemetryEngine& operator=(TelemetryEngine&&) = delete;

  void start();
  void stop();

  /// Non-blocking submission of a raw CCSDS frame. Returns false if the shard ring is full.
  bool submit(std::span<const std::byte> frame) noexcept;

  /// Drains queues until all submitted frames are processed and flushed to the sink.
  void flush_and_wait() noexcept;

  [[nodiscard]] const metrics::MetricsRegistry& metrics() const noexcept { return metrics_; }
  [[nodiscard]] std::size_t worker_count() const noexcept { return workers_.size(); }

 private:
  static constexpr std::size_t kRingCapacity = 4096;

  struct WorkerShard {
    lockfree::SpscRingBuffer<RawFrame, kRingCapacity> in_ring;
    lockfree::SpscRingBuffer<ProcessedItem, kRingCapacity> out_ring;
    protocol::SequenceTracker seq_tracker;
    anomaly::AnomalyDetector detector;
    std::thread thread;

    explicit WorkerShard(anomaly::DetectorConfig det_cfg) : detector(det_cfg) {}
  };

  void worker_loop(std::size_t shard_index);
  void sink_loop();
  [[nodiscard]] std::size_t select_shard(std::span<const std::byte> frame) const noexcept;
  void process_frame(WorkerShard& shard, const RawFrame& raw);

  EngineConfig config_;
  SinkCallback sink_cb_;
  metrics::MetricsRegistry metrics_;
  std::vector<std::unique_ptr<WorkerShard>> workers_;
  std::thread sink_thread_;
  std::atomic<bool> running_{false};
  std::atomic<bool> stopping_{false};
  std::atomic<uint64_t> pending_in_{0};
  std::atomic<uint64_t> pending_out_{0};
};

}  // namespace orbipulse::pipeline
