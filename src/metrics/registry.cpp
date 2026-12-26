#include "orbipulse/metrics/registry.hpp"

#include <sstream>

namespace orbipulse::metrics {

void MetricsRegistry::inc_invalid(protocol::DecodeError err) noexcept {
  frames_invalid_.fetch_add(1, std::memory_order_relaxed);
  switch (err) {
    case protocol::DecodeError::Truncated:
      invalid_truncated_.fetch_add(1, std::memory_order_relaxed);
      break;
    case protocol::DecodeError::Oversized:
      invalid_oversized_.fetch_add(1, std::memory_order_relaxed);
      break;
    case protocol::DecodeError::InvalidVersion:
      invalid_version_.fetch_add(1, std::memory_order_relaxed);
      break;
    case protocol::DecodeError::UnsupportedPacketType:
      invalid_packet_type_.fetch_add(1, std::memory_order_relaxed);
      break;
    case protocol::DecodeError::MissingSecondaryHeader:
      invalid_sec_hdr_.fetch_add(1, std::memory_order_relaxed);
      break;
    case protocol::DecodeError::LengthMismatch:
      invalid_length_.fetch_add(1, std::memory_order_relaxed);
      break;
    case protocol::DecodeError::InvalidSampleCount:
      invalid_sample_count_.fetch_add(1, std::memory_order_relaxed);
      break;
    case protocol::DecodeError::NonFiniteFloat:
      invalid_non_finite_.fetch_add(1, std::memory_order_relaxed);
      break;
    case protocol::DecodeError::CrcMismatch:
      invalid_crc_.fetch_add(1, std::memory_order_relaxed);
      break;
  }
}

void MetricsRegistry::inc_seq_gap(uint16_t missing_count) noexcept {
  seq_gaps_.fetch_add(1, std::memory_order_relaxed);
  seq_gap_missing_.fetch_add(missing_count, std::memory_order_relaxed);
}

void MetricsRegistry::inc_anomaly(anomaly::AnomalyRule rule, anomaly::Severity severity) noexcept {
  switch (rule) {
    case anomaly::AnomalyRule::OutOfLimits:
      anomalies_ool_.fetch_add(1, std::memory_order_relaxed);
      break;
    case anomaly::AnomalyRule::ZScoreSpike:
      anomalies_zscore_.fetch_add(1, std::memory_order_relaxed);
      break;
    case anomaly::AnomalyRule::RateOfChange:
      anomalies_slew_.fetch_add(1, std::memory_order_relaxed);
      break;
    case anomaly::AnomalyRule::StuckSensor:
      anomalies_stuck_.fetch_add(1, std::memory_order_relaxed);
      break;
  }
  if (severity == anomaly::Severity::Critical) {
    anomalies_critical_.fetch_add(1, std::memory_order_relaxed);
  } else {
    anomalies_warning_.fetch_add(1, std::memory_order_relaxed);
  }
}

void MetricsRegistry::observe_latency_ns(uint64_t ns) noexcept {
  latency_count_.fetch_add(1, std::memory_order_relaxed);
  latency_sum_ns_.fetch_add(ns, std::memory_order_relaxed);
  for (std::size_t i = 0; i < kLatencyBucketCount; ++i) {
    if (ns <= kLatencyBoundsNs[i]) {
      latency_buckets_[i].fetch_add(1, std::memory_order_relaxed);
    }
  }
}

MetricsSnapshot MetricsRegistry::snapshot() const noexcept {
  const uint64_t warn = anomalies_warning_.load(std::memory_order_relaxed);
  const uint64_t crit = anomalies_critical_.load(std::memory_order_relaxed);
  return MetricsSnapshot{
      .frames_received = frames_received_.load(std::memory_order_relaxed),
      .frames_decoded = frames_decoded_.load(std::memory_order_relaxed),
      .frames_invalid = frames_invalid_.load(std::memory_order_relaxed),
      .frames_crc_error = invalid_crc_.load(std::memory_order_relaxed),
      .seq_gaps = seq_gaps_.load(std::memory_order_relaxed),
      .seq_gap_missing_packets = seq_gap_missing_.load(std::memory_order_relaxed),
      .seq_duplicates = seq_duplicates_.load(std::memory_order_relaxed),
      .seq_out_of_order = seq_out_of_order_.load(std::memory_order_relaxed),
      .seq_stale = seq_stale_.load(std::memory_order_relaxed),
      .samples_processed = samples_processed_.load(std::memory_order_relaxed),
      .anomalies_total = warn + crit,
      .anomalies_warning = warn,
      .anomalies_critical = crit,
      .ring_drops_ingest = ring_drops_ingest_.load(std::memory_order_relaxed),
      .ring_drops_output = ring_drops_output_.load(std::memory_order_relaxed),
      .sink_batches = sink_batches_.load(std::memory_order_relaxed),
      .sink_errors = sink_errors_.load(std::memory_order_relaxed),
      .latency_count = latency_count_.load(std::memory_order_relaxed),
      .latency_sum_ns = latency_sum_ns_.load(std::memory_order_relaxed),
  };
}

std::string MetricsRegistry::render_prometheus() const {
  const MetricsSnapshot s = snapshot();
  std::ostringstream oss;

  oss << "# HELP orbipulse_frames_received_total Total raw CCSDS frames submitted.\n"
      << "# TYPE orbipulse_frames_received_total counter\n"
      << "orbipulse_frames_received_total " << s.frames_received << "\n"
      << "# HELP orbipulse_frames_decoded_total Total valid CCSDS frames decoded.\n"
      << "# TYPE orbipulse_frames_decoded_total counter\n"
      << "orbipulse_frames_decoded_total " << s.frames_decoded << "\n"
      << "# HELP orbipulse_frames_invalid_total Invalid frames rejected by decode reason.\n"
      << "# TYPE orbipulse_frames_invalid_total counter\n"
      << "orbipulse_frames_invalid_total{reason=\"truncated\"} "
      << invalid_truncated_.load(std::memory_order_relaxed) << "\n"
      << "orbipulse_frames_invalid_total{reason=\"oversized\"} "
      << invalid_oversized_.load(std::memory_order_relaxed) << "\n"
      << "orbipulse_frames_invalid_total{reason=\"invalid_version\"} "
      << invalid_version_.load(std::memory_order_relaxed) << "\n"
      << "orbipulse_frames_invalid_total{reason=\"unsupported_packet_type\"} "
      << invalid_packet_type_.load(std::memory_order_relaxed) << "\n"
      << "orbipulse_frames_invalid_total{reason=\"missing_secondary_header\"} "
      << invalid_sec_hdr_.load(std::memory_order_relaxed) << "\n"
      << "orbipulse_frames_invalid_total{reason=\"length_mismatch\"} "
      << invalid_length_.load(std::memory_order_relaxed) << "\n"
      << "orbipulse_frames_invalid_total{reason=\"invalid_sample_count\"} "
      << invalid_sample_count_.load(std::memory_order_relaxed) << "\n"
      << "orbipulse_frames_invalid_total{reason=\"non_finite_float\"} "
      << invalid_non_finite_.load(std::memory_order_relaxed) << "\n"
      << "orbipulse_frames_invalid_total{reason=\"crc_mismatch\"} " << s.frames_crc_error << "\n"
      << "# HELP orbipulse_sequence_events_total Sequence anomalies detected.\n"
      << "# TYPE orbipulse_sequence_events_total counter\n"
      << "orbipulse_sequence_events_total{type=\"gap\"} " << s.seq_gaps << "\n"
      << "orbipulse_sequence_events_total{type=\"duplicate\"} " << s.seq_duplicates << "\n"
      << "orbipulse_sequence_events_total{type=\"out_of_order\"} " << s.seq_out_of_order << "\n"
      << "orbipulse_sequence_events_total{type=\"stale\"} " << s.seq_stale << "\n"
      << "# HELP orbipulse_seq_gap_missing_packets_total Missing packet count across gaps.\n"
      << "# TYPE orbipulse_seq_gap_missing_packets_total counter\n"
      << "orbipulse_seq_gap_missing_packets_total " << s.seq_gap_missing_packets << "\n"
      << "# HELP orbipulse_samples_processed_total Telemetry samples evaluated.\n"
      << "# TYPE orbipulse_samples_processed_total counter\n"
      << "orbipulse_samples_processed_total " << s.samples_processed << "\n"
      << "# HELP orbipulse_anomalies_total Detected anomalies by rule.\n"
      << "# TYPE orbipulse_anomalies_total counter\n"
      << "orbipulse_anomalies_total{rule=\"OUT_OF_LIMITS\"} "
      << anomalies_ool_.load(std::memory_order_relaxed) << "\n"
      << "orbipulse_anomalies_total{rule=\"ZSCORE_SPIKE\"} "
      << anomalies_zscore_.load(std::memory_order_relaxed) << "\n"
      << "orbipulse_anomalies_total{rule=\"RATE_OF_CHANGE\"} "
      << anomalies_slew_.load(std::memory_order_relaxed) << "\n"
      << "orbipulse_anomalies_total{rule=\"STUCK_SENSOR\"} "
      << anomalies_stuck_.load(std::memory_order_relaxed) << "\n"
      << "# HELP orbipulse_anomalies_by_severity_total Detected anomalies by severity.\n"
      << "# TYPE orbipulse_anomalies_by_severity_total counter\n"
      << "orbipulse_anomalies_by_severity_total{severity=\"WARNING\"} " << s.anomalies_warning
      << "\n"
      << "orbipulse_anomalies_by_severity_total{severity=\"CRITICAL\"} " << s.anomalies_critical
      << "\n"
      << "# HELP orbipulse_ring_buffer_drops_total Drops due to full SPSC ring buffers.\n"
      << "# TYPE orbipulse_ring_buffer_drops_total counter\n"
      << "orbipulse_ring_buffer_drops_total{stage=\"ingest\"} " << s.ring_drops_ingest << "\n"
      << "orbipulse_ring_buffer_drops_total{stage=\"output\"} " << s.ring_drops_output << "\n"
      << "# HELP orbipulse_sink_batches_total Total batches flushed to persistence sink.\n"
      << "# TYPE orbipulse_sink_batches_total counter\n"
      << "orbipulse_sink_batches_total " << s.sink_batches << "\n"
      << "# HELP orbipulse_sink_errors_total Persistence sink flush failures.\n"
      << "# TYPE orbipulse_sink_errors_total counter\n"
      << "orbipulse_sink_errors_total " << s.sink_errors << "\n"
      << "# HELP orbipulse_frame_processing_seconds Frame decode + anomaly latency.\n"
      << "# TYPE orbipulse_frame_processing_seconds histogram\n";

  const std::array<const char*, kLatencyBucketCount> le_labels{
      "0.000001", "0.000005", "0.000010", "0.000025", "0.000050",
      "0.000100", "0.000500", "0.001000", "0.005000"};
  for (std::size_t i = 0; i < kLatencyBucketCount; ++i) {
    oss << "orbipulse_frame_processing_seconds_bucket{le=\"" << le_labels[i] << "\"} "
        << latency_buckets_[i].load(std::memory_order_relaxed) << "\n";
  }
  oss << "orbipulse_frame_processing_seconds_bucket{le=\"+Inf\"} " << s.latency_count << "\n"
      << "orbipulse_frame_processing_seconds_sum "
      << (static_cast<double>(s.latency_sum_ns) / 1'000'000'000.0) << "\n"
      << "orbipulse_frame_processing_seconds_count " << s.latency_count << "\n";

  return oss.str();
}

}  // namespace orbipulse::metrics
