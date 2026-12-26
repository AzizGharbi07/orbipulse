#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <span>
#include <string>

#include "orbipulse/pipeline/engine.hpp"
#include "orbipulse/protocol/ccsds.hpp"

using orbipulse::pipeline::EngineConfig;
using orbipulse::pipeline::ProcessedItem;
using orbipulse::pipeline::TelemetryEngine;
using orbipulse::protocol::TelemetryPacket;
using orbipulse::protocol::TelemetrySample;

namespace {

std::array<std::byte, orbipulse::protocol::kMaxFrameSize> encode_into_buf(const TelemetryPacket& p,
                                                                          std::size_t& out_size) {
  std::array<std::byte, orbipulse::protocol::kMaxFrameSize> buf{};
  out_size = orbipulse::protocol::encode_packet(p, buf);
  return buf;
}

}  // namespace

TEST_CASE("TelemetryEngine processes streams, suppresses duplicates, and exports metrics",
          "[pipeline]") {
  std::atomic<uint64_t> persisted_packets{0};
  std::atomic<uint64_t> persisted_anomalies{0};

  EngineConfig cfg{};
  cfg.worker_count = 4;
  cfg.sink_batch_size = 16;
  cfg.sink_flush_ms = 10;

  TelemetryEngine engine(cfg, [&](std::span<const ProcessedItem> batch) {
    for (const auto& item : batch) {
      if (item.has_packet) {
        persisted_packets.fetch_add(1, std::memory_order_relaxed);
      }
      persisted_anomalies.fetch_add(item.anomalies.size(), std::memory_order_relaxed);
    }
    return true;
  });

  engine.start();

  std::size_t sz = 0;
  // Valid packet 0
  TelemetryPacket p0{};
  p0.apid = 0x101U;
  p0.seq_count = 0U;
  p0.timestamp_us = 1'000'000ULL;
  p0.spacecraft_id = 0x0E5AU;
  p0.sample_count = 1U;
  p0.samples[0] = TelemetrySample{.channel_id = 1001U, .value = 28.0F, .quality_flags = 0U};
  auto f0 = encode_into_buf(p0, sz);
  REQUIRE(engine.submit(std::span<const std::byte>(f0.data(), sz)));
  // Duplicate packet 0 -> must be suppressed
  REQUIRE(engine.submit(std::span<const std::byte>(f0.data(), sz)));

  // Corrupted CRC packet
  auto bad = f0;
  bad[19] ^= std::byte{0xFF};
  REQUIRE(engine.submit(std::span<const std::byte>(bad.data(), sz)));

  // Skip seq 1, send seq 2 with OUT_OF_LIMITS voltage
  TelemetryPacket p2 = p0;
  p2.seq_count = 2U;
  p2.timestamp_us = 3'000'000ULL;
  p2.samples[0].value = 36.0F;
  auto f2 = encode_into_buf(p2, sz);
  REQUIRE(engine.submit(std::span<const std::byte>(f2.data(), sz)));

  engine.flush_and_wait();
  engine.stop();

  const auto snap = engine.metrics().snapshot();
  REQUIRE(snap.frames_received == 4U);
  REQUIRE(snap.frames_decoded == 3U);
  REQUIRE(snap.frames_crc_error == 1U);
  REQUIRE(snap.seq_duplicates == 1U);
  REQUIRE(snap.seq_gaps == 1U);
  REQUIRE(snap.seq_gap_missing_packets == 1U);
  REQUIRE(persisted_packets.load() == 2U);
  REQUIRE(persisted_anomalies.load() >= 1U);
  REQUIRE(snap.ring_drops_ingest == 0U);

  const std::string prom = engine.metrics().render_prometheus();
  REQUIRE(prom.find("orbipulse_frames_decoded_total 3") != std::string::npos);
  REQUIRE(prom.find("orbipulse_anomalies_total{rule=\"OUT_OF_LIMITS\"} 1") != std::string::npos);
}
