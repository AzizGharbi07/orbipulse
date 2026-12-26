#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <random>
#include <string>
#include <thread>

#include "orbipulse/anomaly/channel_catalog.hpp"
#include "orbipulse/io/zmq_transport.hpp"
#include "orbipulse/logging/logger.hpp"
#include "orbipulse/protocol/ccsds.hpp"

namespace {

std::atomic<bool> g_shutdown{false};

void signal_handler(int /*signum*/) {
  g_shutdown.store(true, std::memory_order_release);
}

std::string env_or(const char* name, const char* fallback) {
  const char* val = std::getenv(name);
  return (val != nullptr && val[0] != '\0') ? std::string(val) : std::string(fallback);
}

}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGINT, signal_handler);
  std::signal(SIGTERM, signal_handler);

  std::string endpoint = env_or("ORBIPULSE_SIM_ENDPOINT", "tcp://orbipulse-engine:5555");
  int rate_hz = std::max(1, std::atoi(env_or("ORBIPULSE_SIM_RATE_HZ", "200").c_str()));
  double fault_rate = std::atof(env_or("ORBIPULSE_SIM_FAULT_RATE", "0.02").c_str());
  uint64_t seed = 20260707ULL;
  uint64_t max_packets = 0;  // 0 => run forever

  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string flag = argv[i];
    const std::string val = argv[i + 1];
    if (flag == "--endpoint") {
      endpoint = val;
    } else if (flag == "--rate-hz") {
      rate_hz = std::max(1, std::atoi(val.c_str()));
    } else if (flag == "--fault-rate") {
      fault_rate = std::atof(val.c_str());
    } else if (flag == "--seed") {
      seed = static_cast<uint64_t>(std::strtoull(val.c_str(), nullptr, 10));
    } else if (flag == "--max-packets") {
      max_packets = static_cast<uint64_t>(std::strtoull(val.c_str(), nullptr, 10));
    }
  }

  orbipulse::io::ZmqPublisher pub(endpoint, false);
  orbipulse::logging::log_json("info", "sim",
                               "Streaming CCSDS telemetry to " + endpoint + " at " +
                                   std::to_string(rate_hz) + " Hz");

  std::mt19937 rng(static_cast<uint32_t>(seed));
  std::normal_distribution<double> gauss(0.0, 1.0);
  std::uniform_real_distribution<double> prob(0.0, 1.0);

  const auto spacecraft = orbipulse::anomaly::default_spacecraft();
  const auto channels = orbipulse::anomaly::default_channels();
  std::array<uint16_t, 16> seq_counters{};
  std::array<std::byte, orbipulse::protocol::kMaxFrameSize> frame_buf{};

  const auto period = std::chrono::microseconds(1'000'000 / rate_hz);
  uint64_t sent = 0;
  std::size_t idx = 0;

  while (!g_shutdown.load(std::memory_order_acquire) &&
         (max_packets == 0U || sent < max_packets)) {
    const auto sc = spacecraft[idx % spacecraft.size()];
    const auto ch = channels[(idx / spacecraft.size()) % channels.size()];
    const std::size_t stream_slot = idx % (spacecraft.size() * channels.size());
    ++idx;

    double value = ch.nominal + (std::clamp(gauss(rng), -2.2, 2.2) * ch.noise_sigma);
    const double roll = prob(rng);
    bool corrupt_crc = false;
    bool duplicate_send = false;
    if (roll < fault_rate * 0.5) {
      value = ch.max_limit + 3.5;  // Hard OOL anomaly
    } else if (roll < fault_rate * 0.75) {
      corrupt_crc = true;
    } else if (roll < fault_rate * 0.90) {
      duplicate_send = true;
    } else if (roll < fault_rate) {
      seq_counters[stream_slot] =
          static_cast<uint16_t>((seq_counters[stream_slot] + 2U) & orbipulse::protocol::kSeqCountMask);
    }

    const auto now_us = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());

    orbipulse::protocol::TelemetryPacket pkt{};
    pkt.apid = ch.apid;
    pkt.seq_count = seq_counters[stream_slot];
    pkt.timestamp_us = now_us;
    pkt.spacecraft_id = sc.id;
    pkt.subsystem_id = ch.subsystem_id;
    pkt.sample_count = 1U;
    pkt.samples[0] = orbipulse::protocol::TelemetrySample{
        .channel_id = ch.channel_id,
        .value = static_cast<float>(value),
        .quality_flags = 0U,
    };

    const std::size_t n = orbipulse::protocol::encode_packet(pkt, frame_buf);
    if (n > 0U) {
      if (corrupt_crc) {
        frame_buf[n - 1U] ^= std::byte{0x5A};
      }
      pub.send(std::span<const std::byte>(frame_buf.data(), n));
      ++sent;
      if (duplicate_send && (max_packets == 0U || sent < max_packets)) {
        pub.send(std::span<const std::byte>(frame_buf.data(), n));
        ++sent;
      }
    }

    seq_counters[stream_slot] =
        static_cast<uint16_t>((seq_counters[stream_slot] + 1U) & orbipulse::protocol::kSeqCountMask);
    std::this_thread::sleep_for(period);
  }

  orbipulse::logging::log_json("info", "sim", "Simulator exiting; packets sent=" + std::to_string(sent));
  return 0;
}
