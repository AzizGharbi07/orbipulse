#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

#include "orbipulse/anomaly/detector.hpp"
#include "orbipulse/protocol/ccsds.hpp"

namespace orbipulse::metrics {

inline constexpr std::size_t kLatencyBucketCount = 9;
inline constexpr std::array<uint64_t, kLatencyBucketCount> kLatencyBoundsNs{
    1000ULL, 5000ULL, 10000ULL, 25000ULL, 50000ULL, 100000ULL, 500000ULL, 1000000ULL, 5000000ULL};

struct MetricsSnapshot {
  uint64_t frames_received{0};
  uint64_t frames_decoded{0};
  uint64_t frames_invalid{0};
  uint64_t frames_crc_error{0};
  uint64_t seq_gaps{0};
  uint64_t seq_gap_missing_packets{0};
  uint64_t seq_duplicates{0};
  uint64_t seq_out_of_order{0};
  uint64_t seq_stale{0};
  uint64_t samples_processed{0};
  uint64_t anomalies_total{0};
  uint64_t anomalies_warning{0};
  uint64_t anomalies_critical{0};
  uint64_t ring_drops_ingest{0};
  uint64_t ring_drops_output{0};
  uint64_t sink_batches{0};
  uint64_t sink_errors{0};
  uint64_t latency_count{0};
  uint64_t latency_sum_ns{0};
};

class MetricsRegistry {
 public:
  MetricsRegistry() = default;

  void inc_received() noexcept { frames_received_.fetch_add(1, std::memory_order_relaxed); }
  void inc_decoded() noexcept { frames_decoded_.fetch_add(1, std::memory_order_relaxed); }
  void inc_invalid(protocol::DecodeError err) noexcept;
  void inc_seq_gap(uint16_t missing_count) noexcept;
  void inc_seq_duplicate() noexcept { seq_duplicates_.fetch_add(1, std::memory_order_relaxed); }
  void inc_seq_out_of_order() noexcept { seq_out_of_order_.fetch_add(1, std::memory_order_relaxed); }
  void inc_seq_stale() noexcept { seq_stale_.fetch_add(1, std::memory_order_relaxed); }
  void inc_samples(uint64_t count) noexcept {
    samples_processed_.fetch_add(count, std::memory_order_relaxed);
  }
  void inc_anomaly(anomaly::AnomalyRule rule, anomaly::Severity severity) noexcept;
  void inc_ring_drop_ingest() noexcept { ring_drops_ingest_.fetch_add(1, std::memory_order_relaxed); }
  void inc_ring_drop_output() noexcept { ring_drops_output_.fetch_add(1, std::memory_order_relaxed); }
  void inc_sink_batch() noexcept { sink_batches_.fetch_add(1, std::memory_order_relaxed); }
  void inc_sink_error() noexcept { sink_errors_.fetch_add(1, std::memory_order_relaxed); }
  void observe_latency_ns(uint64_t ns) noexcept;

  [[nodiscard]] MetricsSnapshot snapshot() const noexcept;
  [[nodiscard]] std::string render_prometheus() const;

 private:
  std::atomic<uint64_t> frames_received_{0};
  std::atomic<uint64_t> frames_decoded_{0};
  std::atomic<uint64_t> frames_invalid_{0};
  std::atomic<uint64_t> invalid_truncated_{0};
  std::atomic<uint64_t> invalid_oversized_{0};
  std::atomic<uint64_t> invalid_version_{0};
  std::atomic<uint64_t> invalid_packet_type_{0};
  std::atomic<uint64_t> invalid_sec_hdr_{0};
  std::atomic<uint64_t> invalid_length_{0};
  std::atomic<uint64_t> invalid_sample_count_{0};
  std::atomic<uint64_t> invalid_non_finite_{0};
  std::atomic<uint64_t> invalid_crc_{0};

  std::atomic<uint64_t> seq_gaps_{0};
  std::atomic<uint64_t> seq_gap_missing_{0};
  std::atomic<uint64_t> seq_duplicates_{0};
  std::atomic<uint64_t> seq_out_of_order_{0};
  std::atomic<uint64_t> seq_stale_{0};

  std::atomic<uint64_t> samples_processed_{0};
  std::atomic<uint64_t> anomalies_ool_{0};
  std::atomic<uint64_t> anomalies_zscore_{0};
  std::atomic<uint64_t> anomalies_slew_{0};
  std::atomic<uint64_t> anomalies_stuck_{0};
  std::atomic<uint64_t> anomalies_warning_{0};
  std::atomic<uint64_t> anomalies_critical_{0};

  std::atomic<uint64_t> ring_drops_ingest_{0};
  std::atomic<uint64_t> ring_drops_output_{0};
  std::atomic<uint64_t> sink_batches_{0};
  std::atomic<uint64_t> sink_errors_{0};

  std::array<std::atomic<uint64_t>, kLatencyBucketCount> latency_buckets_{};
  std::atomic<uint64_t> latency_count_{0};
  std::atomic<uint64_t> latency_sum_ns_{0};
};

}  // namespace orbipulse::metrics
