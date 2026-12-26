#include "orbipulse/pipeline/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace orbipulse::pipeline {

namespace {

uint64_t steady_now_ns() noexcept {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count());
}

uint64_t wall_now_us() noexcept {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                   std::chrono::system_clock::now().time_since_epoch())
                                   .count());
}

}  // namespace

std::string_view to_string(AuditEventType type) noexcept {
  switch (type) {
    case AuditEventType::DecodeError:
      return "DECODE_ERROR";
    case AuditEventType::SequenceGap:
      return "SEQUENCE_GAP";
    case AuditEventType::SequenceDuplicate:
      return "SEQUENCE_DUPLICATE";
    case AuditEventType::SequenceOutOfOrder:
      return "SEQUENCE_OUT_OF_ORDER";
    case AuditEventType::SequenceStale:
      return "SEQUENCE_STALE";
  }
  return "UNKNOWN";
}

TelemetryEngine::TelemetryEngine(EngineConfig config, SinkCallback sink_cb)
    : config_(config), sink_cb_(std::move(sink_cb)) {
  std::size_t count = config_.worker_count;
  if (count == 0U) {
    const unsigned hw = std::thread::hardware_concurrency();
    count = std::clamp<std::size_t>(hw == 0U ? 2U : hw, 1U, 4U);
  }
  workers_.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    workers_.push_back(std::make_unique<WorkerShard>(config_.detector_config));
  }
}

TelemetryEngine::~TelemetryEngine() {
  stop();
}

void TelemetryEngine::start() {
  if (running_.exchange(true)) {
    return;
  }
  stopping_.store(false, std::memory_order_release);
  sink_thread_ = std::thread([this]() { sink_loop(); });
  for (std::size_t i = 0; i < workers_.size(); ++i) {
    workers_[i]->thread = std::thread([this, i]() { worker_loop(i); });
  }
}

void TelemetryEngine::stop() {
  if (!running_.exchange(false)) {
    return;
  }
  stopping_.store(true, std::memory_order_release);
  for (auto& worker : workers_) {
    if (worker->thread.joinable()) {
      worker->thread.join();
    }
  }
  if (sink_thread_.joinable()) {
    sink_thread_.join();
  }
}

std::size_t TelemetryEngine::select_shard(std::span<const std::byte> frame) const noexcept {
  if (workers_.size() <= 1U) {
    return 0U;
  }
  const auto sc_opt = protocol::peek_spacecraft_id(frame);
  if (!sc_opt.has_value()) {
    return 0U;
  }
  const uint16_t apid = protocol::peek_apid(frame);
  const uint32_t hash = (static_cast<uint32_t>(*sc_opt) * 2654435761U) ^
                        (static_cast<uint32_t>(apid) * 40503U);
  return static_cast<std::size_t>(hash) % workers_.size();
}

bool TelemetryEngine::submit(std::span<const std::byte> frame) noexcept {
  metrics_.inc_received();
  RawFrame raw{};
  raw.ingested_at_ns = steady_now_ns();
  if (frame.size() > protocol::kMaxFrameSize) {
    raw.size = protocol::kMaxFrameSize;
    std::memcpy(raw.bytes.data(), frame.data(), protocol::kMaxFrameSize);
  } else {
    raw.size = frame.size();
    if (!frame.empty()) {
      std::memcpy(raw.bytes.data(), frame.data(), frame.size());
    }
  }

  const std::size_t shard_idx = select_shard(frame);
  pending_in_.fetch_add(1, std::memory_order_release);
  if (!workers_[shard_idx]->in_ring.try_push(raw)) {
    pending_in_.fetch_sub(1, std::memory_order_release);
    metrics_.inc_ring_drop_ingest();
    return false;
  }
  return true;
}

void TelemetryEngine::flush_and_wait() noexcept {
  while (pending_in_.load(std::memory_order_acquire) > 0U ||
         pending_out_.load(std::memory_order_acquire) > 0U) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

void TelemetryEngine::process_frame(WorkerShard& shard, const RawFrame& raw) {
  const auto frame_span = std::span<const std::byte>(raw.bytes.data(), raw.size);
  const protocol::DecodeResult decoded = protocol::decode_packet(frame_span);

  ProcessedItem item{};
  if (!decoded.packet.has_value()) {
    const protocol::DecodeError err = decoded.error.value_or(protocol::DecodeError::Truncated);
    metrics_.inc_invalid(err);
    item.audit_events.push_back(AuditEvent{
        .type = AuditEventType::DecodeError,
        .spacecraft_id = protocol::peek_spacecraft_id(frame_span).value_or(0U),
        .apid = protocol::peek_apid(frame_span),
        .seq_count = 0U,
        .detail_count = 1U,
        .observed_at_us = wall_now_us(),
        .reason = std::string(protocol::to_string(err)),
    });
  } else {
    const protocol::TelemetryPacket& pkt = *decoded.packet;
    metrics_.inc_decoded();

    const protocol::SequenceOutcome seq_out =
        shard.seq_tracker.observe(pkt.spacecraft_id, pkt.apid, pkt.seq_count);
    switch (seq_out.status) {
      case protocol::SequenceStatus::First:
      case protocol::SequenceStatus::InOrder:
        break;
      case protocol::SequenceStatus::Gap:
        metrics_.inc_seq_gap(seq_out.gap_count);
        item.audit_events.push_back(AuditEvent{
            .type = AuditEventType::SequenceGap,
            .spacecraft_id = pkt.spacecraft_id,
            .apid = pkt.apid,
            .seq_count = pkt.seq_count,
            .detail_count = seq_out.gap_count,
            .observed_at_us = pkt.timestamp_us,
            .reason = "sequence_gap",
        });
        break;
      case protocol::SequenceStatus::Duplicate:
        metrics_.inc_seq_duplicate();
        item.audit_events.push_back(AuditEvent{
            .type = AuditEventType::SequenceDuplicate,
            .spacecraft_id = pkt.spacecraft_id,
            .apid = pkt.apid,
            .seq_count = pkt.seq_count,
            .detail_count = 1U,
            .observed_at_us = pkt.timestamp_us,
            .reason = "duplicate_packet",
        });
        break;
      case protocol::SequenceStatus::OutOfOrder:
        metrics_.inc_seq_out_of_order();
        item.audit_events.push_back(AuditEvent{
            .type = AuditEventType::SequenceOutOfOrder,
            .spacecraft_id = pkt.spacecraft_id,
            .apid = pkt.apid,
            .seq_count = pkt.seq_count,
            .detail_count = 1U,
            .observed_at_us = pkt.timestamp_us,
            .reason = "out_of_order_packet",
        });
        break;
      case protocol::SequenceStatus::Stale:
        metrics_.inc_seq_stale();
        item.audit_events.push_back(AuditEvent{
            .type = AuditEventType::SequenceStale,
            .spacecraft_id = pkt.spacecraft_id,
            .apid = pkt.apid,
            .seq_count = pkt.seq_count,
            .detail_count = 1U,
            .observed_at_us = pkt.timestamp_us,
            .reason = "stale_packet",
        });
        break;
    }

    // Suppress duplicate packet samples so downstream DB and detectors stay idempotent.
    if (seq_out.status != protocol::SequenceStatus::Duplicate) {
      item.has_packet = true;
      item.packet = pkt;
      metrics_.inc_samples(pkt.sample_count);
      for (std::size_t i = 0; i < pkt.sample_count; ++i) {
        shard.detector.evaluate(pkt, pkt.samples[i], item.anomalies);
      }
      for (const anomaly::AnomalyEvent& ev : item.anomalies) {
        metrics_.inc_anomaly(ev.rule, ev.severity);
      }
    }
  }

  const uint64_t elapsed_ns = steady_now_ns() - raw.ingested_at_ns;
  metrics_.observe_latency_ns(elapsed_ns);

  if (sink_cb_) {
    pending_out_.fetch_add(1, std::memory_order_release);
    if (!shard.out_ring.try_push(std::move(item))) {
      pending_out_.fetch_sub(1, std::memory_order_release);
      metrics_.inc_ring_drop_output();
    }
  }
}

void TelemetryEngine::worker_loop(std::size_t shard_index) {
  WorkerShard& shard = *workers_[shard_index];
  RawFrame raw{};
  while (true) {
    if (shard.in_ring.try_pop(raw)) {
      process_frame(shard, raw);
      pending_in_.fetch_sub(1, std::memory_order_release);
    } else if (stopping_.load(std::memory_order_acquire) && shard.in_ring.empty_approx()) {
      break;
    } else {
      std::this_thread::yield();
    }
  }
}

void TelemetryEngine::sink_loop() {
  std::vector<ProcessedItem> batch;
  batch.reserve(config_.sink_batch_size);
  auto last_flush = std::chrono::steady_clock::now();

  auto flush_batch = [&]() {
    if (batch.empty()) {
      return;
    }
    const std::size_t n = batch.size();
    if (sink_cb_) {
      if (sink_cb_(batch)) {
        metrics_.inc_sink_batch();
      } else {
        metrics_.inc_sink_error();
      }
    }
    batch.clear();
    pending_out_.fetch_sub(n, std::memory_order_release);
    last_flush = std::chrono::steady_clock::now();
  };

  while (true) {
    std::size_t drained = 0;
    ProcessedItem item{};
    for (auto& worker : workers_) {
      while (batch.size() < config_.sink_batch_size && worker->out_ring.try_pop(item)) {
        batch.push_back(std::move(item));
        ++drained;
      }
    }

    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - last_flush)
                                .count();
    if (batch.size() >= config_.sink_batch_size ||
        (!batch.empty() && elapsed_ms >= static_cast<int64_t>(config_.sink_flush_ms))) {
      flush_batch();
    }

    if (drained == 0U) {
      if (stopping_.load(std::memory_order_acquire) &&
          pending_in_.load(std::memory_order_acquire) == 0U &&
          pending_out_.load(std::memory_order_acquire) == 0U) {
        flush_batch();
        break;
      }
      if (stopping_.load(std::memory_order_acquire) &&
          pending_in_.load(std::memory_order_acquire) == 0U && !batch.empty()) {
        flush_batch();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
}

}  // namespace orbipulse::pipeline
