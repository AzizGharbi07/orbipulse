#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <span>
#include <thread>
#include <vector>

#include "orbipulse/lockfree/spsc_ring_buffer.hpp"
#include "orbipulse/pipeline/engine.hpp"
#include "orbipulse/protocol/ccsds.hpp"
#include "orbipulse/protocol/crc16.hpp"

namespace {

using Clock = std::chrono::steady_clock;

template <typename T>
double percentile(std::vector<T>& sorted, double p) noexcept {
  if (sorted.empty()) {
    return 0.0;
  }
  const auto idx = static_cast<std::size_t>(
      std::clamp(p * static_cast<double>(sorted.size() - 1U), 0.0,
                 static_cast<double>(sorted.size() - 1U)));
  return static_cast<double>(sorted[idx]);
}

std::vector<std::byte> make_frame(uint16_t sc, uint16_t apid, uint16_t seq, uint8_t sample_count) {
  orbipulse::protocol::TelemetryPacket pkt{};
  pkt.apid = apid;
  pkt.seq_count = seq;
  pkt.timestamp_us = 1766750000000000ULL + (static_cast<uint64_t>(seq) * 1000ULL);
  pkt.spacecraft_id = sc;
  pkt.subsystem_id = 1U;
  pkt.sample_count = sample_count;
  for (uint8_t i = 0; i < sample_count; ++i) {
    pkt.samples[i] = orbipulse::protocol::TelemetrySample{
        .channel_id = static_cast<uint16_t>((i % 2U == 0U) ? 1001U : 1002U),
        .value = (i % 2U == 0U) ? 28.1F : 9.6F,
        .quality_flags = 0U,
    };
  }
  std::array<std::byte, orbipulse::protocol::kMaxFrameSize> buf{};
  const std::size_t n = orbipulse::protocol::encode_packet(pkt, buf);
  return std::vector<std::byte>(buf.data(), buf.data() + n);
}

void bench_crc16() {
  constexpr std::size_t kIterations = 1'000'000;
  const auto frame = make_frame(0x0E5AU, 0x101U, 1U, 8U);
  const auto span = std::span<const std::byte>(frame.data(), frame.size());

  volatile uint16_t sink = 0;
  const auto t0 = Clock::now();
  for (std::size_t i = 0; i < kIterations; ++i) {
    sink = static_cast<uint16_t>(sink ^ orbipulse::protocol::crc16_ccitt_false(span));
  }
  const auto elapsed_ns =
      static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count());
  const double total_mb =
      (static_cast<double>(kIterations) * static_cast<double>(frame.size())) / (1024.0 * 1024.0);
  const double mb_per_s = total_mb / (elapsed_ns / 1e9);
  const double ns_per_frame = elapsed_ns / static_cast<double>(kIterations);

  std::cout << std::fixed << std::setprecision(2)
            << "[CRC-16/CCITT-FALSE] frame=" << frame.size() << "B  iters=" << kIterations
            << "  throughput=" << mb_per_s << " MB/s  latency=" << ns_per_frame << " ns/frame\n";
}

void bench_ccsds_decode() {
  constexpr std::size_t kIterations = 500'000;
  const auto frame = make_frame(0x0E5AU, 0x101U, 1U, 4U);
  const auto span = std::span<const std::byte>(frame.data(), frame.size());

  volatile uint64_t ok_count = 0;
  std::vector<uint64_t> lats;
  lats.reserve(kIterations / 100);

  const auto t0 = Clock::now();
  for (std::size_t i = 0; i < kIterations; ++i) {
    const bool sample_lat = (i % 100U == 0U);
    const auto s0 = sample_lat ? Clock::now() : Clock::time_point{};
    const auto res = orbipulse::protocol::decode_packet(span);
    if (sample_lat) {
      lats.push_back(static_cast<uint64_t>(
          std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - s0).count()));
    }
    if (res.packet.has_value()) {
      ok_count = ok_count + 1U;
    }
  }
  const auto elapsed_s =
      static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count()) /
      1e9;
  std::sort(lats.begin(), lats.end());
  std::cout << std::fixed << std::setprecision(1)
            << "[CCSDS Decode] frame=" << frame.size() << "B (4 samples)  throughput="
            << (static_cast<double>(kIterations) / elapsed_s) << " frames/s"
            << "  p50=" << percentile(lats, 0.50) << "ns"
            << "  p95=" << percentile(lats, 0.95) << "ns"
            << "  p99=" << percentile(lats, 0.99) << "ns\n";
}

void bench_spsc_ring() {
  constexpr uint64_t kItems = 2'000'000ULL;
  orbipulse::lockfree::SpscRingBuffer<uint64_t, 4096> ring;

  const auto t0 = Clock::now();
  std::thread producer([&]() {
    for (uint64_t i = 0; i < kItems; ++i) {
      while (!ring.try_push(i)) {
        std::this_thread::yield();
      }
    }
  });
  uint64_t popped = 0;
  std::thread consumer([&]() {
    uint64_t val = 0;
    while (popped < kItems) {
      if (ring.try_pop(val)) {
        ++popped;
      } else {
        std::this_thread::yield();
      }
    }
  });
  producer.join();
  consumer.join();

  const double elapsed_s =
      static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count()) /
      1e9;
  const double mops = (static_cast<double>(kItems) / elapsed_s) / 1e6;
  std::cout << std::fixed << std::setprecision(2)
            << "[SPSC Ring Cross-Thread] items=" << kItems << "  throughput=" << mops
            << " M ops/s  elapsed=" << (elapsed_s * 1000.0) << " ms\n";
}

void bench_pipeline(std::size_t workers) {
  constexpr std::size_t kPackets = 100'000;
  constexpr uint8_t kSamplesPerPacket = 2;
  constexpr std::array<uint16_t, 4> kApids{0x101U, 0x102U, 0x103U, 0x104U};
  constexpr std::array<uint16_t, 2> kSpacecraft{0x0E5AU, 0x0E5BU};

  std::vector<std::vector<std::byte>> frames;
  frames.reserve(kPackets);
  std::array<uint16_t, 8> seqs{};
  for (std::size_t i = 0; i < kPackets; ++i) {
    const std::size_t slot = i % 8U;
    frames.push_back(make_frame(kSpacecraft[slot % 2U], kApids[slot / 2U], seqs[slot], kSamplesPerPacket));
    seqs[slot] = static_cast<uint16_t>((seqs[slot] + 1U) & orbipulse::protocol::kSeqCountMask);
  }

  orbipulse::pipeline::EngineConfig cfg{};
  cfg.worker_count = workers;
  cfg.sink_batch_size = 256;
  cfg.sink_flush_ms = 20;

  orbipulse::pipeline::TelemetryEngine engine(
      cfg, [](std::span<const orbipulse::pipeline::ProcessedItem> /*batch*/) { return true; });
  engine.start();

  const auto t0 = Clock::now();
  for (const auto& f : frames) {
    while (!engine.submit(f)) {
      std::this_thread::yield();
    }
  }
  engine.flush_and_wait();
  const double elapsed_s =
      static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count()) /
      1e9;
  engine.stop();

  const auto s = engine.metrics().snapshot();
  const double pkt_s = static_cast<double>(s.frames_decoded) / elapsed_s;
  const double smp_s = static_cast<double>(s.samples_processed) / elapsed_s;
  const double avg_us =
      s.latency_count == 0U
          ? 0.0
          : (static_cast<double>(s.latency_sum_ns) / static_cast<double>(s.latency_count)) / 1000.0;

  std::cout << std::fixed << std::setprecision(1)
            << "[Pipeline workers=" << workers << "] packets=" << s.frames_decoded
            << "  throughput=" << pkt_s << " pkt/s (" << smp_s << " samples/s)"
            << "  avg_lat=" << avg_us << " us"
            << "  drops=" << (s.ring_drops_ingest + s.ring_drops_output) << "\n";
}

}  // namespace

int main() {
  std::cout << "=== orbipulse Release Benchmarks ===\n";
  bench_crc16();
  bench_ccsds_decode();
  bench_spsc_ring();
  bench_pipeline(1);
  bench_pipeline(2);
  bench_pipeline(4);
  return 0;
}
