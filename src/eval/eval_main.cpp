#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <random>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "orbipulse/anomaly/channel_catalog.hpp"
#include "orbipulse/anomaly/detector.hpp"
#include "orbipulse/pipeline/engine.hpp"
#include "orbipulse/protocol/ccsds.hpp"

namespace {

using orbipulse::anomaly::AnomalyRule;
using orbipulse::anomaly::ChannelSpec;
using orbipulse::pipeline::ProcessedItem;
using orbipulse::pipeline::TelemetryEngine;
using orbipulse::protocol::TelemetryPacket;
using orbipulse::protocol::TelemetrySample;

using FaultKey = std::tuple<uint16_t, uint16_t, uint16_t, uint16_t, AnomalyRule>;

std::vector<std::byte> encode_frame(const TelemetryPacket& pkt) {
  std::array<std::byte, orbipulse::protocol::kMaxFrameSize> buf{};
  const std::size_t n = orbipulse::protocol::encode_packet(pkt, buf);
  return std::vector<std::byte>(buf.data(), buf.data() + n);
}

}  // namespace

int main() {
  std::mt19937 rng(20260707U);
  std::normal_distribution<double> unit_norm(0.0, 1.0);

  constexpr uint16_t kSc = 0x0E5AU;
  const ChannelSpec& ch_volt = orbipulse::anomaly::default_channels()[0];   // 1001, APID 0x101
  const ChannelSpec& ch_rw = orbipulse::anomaly::default_channels()[2];     // 2001, APID 0x102
  const ChannelSpec& ch_temp = orbipulse::anomaly::default_channels()[4];   // 3001, APID 0x103
  const ChannelSpec& ch_snr = orbipulse::anomaly::default_channels()[6];    // 4001, APID 0x104

  std::set<FaultKey> expected_faults;
  std::vector<std::vector<std::byte>> wire_frames;
  wire_frames.reserve(2200);

  uint64_t ts_us = 1766750000000000ULL;
  uint16_t seq_eps = 0U;
  uint16_t seq_aocs = 0U;
  uint16_t seq_thm = 0U;
  uint16_t seq_rf = 0U;

  uint64_t injected_crc = 0;
  uint64_t injected_dup = 0;
  uint64_t injected_gap = 0;
  uint64_t injected_ooo = 0;

  auto make_pkt = [&](const ChannelSpec& ch, uint16_t seq, double val) {
    TelemetryPacket p{};
    p.apid = ch.apid;
    p.seq_count = seq;
    p.timestamp_us = ts_us;
    p.spacecraft_id = kSc;
    p.subsystem_id = ch.subsystem_id;
    p.sample_count = 1U;
    p.samples[0] = TelemetrySample{
        .channel_id = ch.channel_id,
        .value = static_cast<float>(val),
        .quality_flags = 0U,
    };
    return p;
  };

  auto normal_val = [&](const ChannelSpec& ch) {
    const double n = std::clamp(unit_norm(rng), -2.0, 2.0);
    return ch.nominal + (n * ch.noise_sigma);
  };

  // Generate 500 frames per APID (2,000 base frames) with controlled ground-truth faults.
  for (int step = 0; step < 500; ++step) {
    ts_us += 1'000'000ULL;  // 1 Hz per step

    // EPS channel: inject hard OUT_OF_LIMITS spikes (expected OOL)
    double v_volt = normal_val(ch_volt);
    if (step >= 100 && step < 450 && (step % 70 == 0)) {
      v_volt = 35.5;  // > max_limit 32.0
      expected_faults.emplace(kSc, ch_volt.apid, seq_eps, ch_volt.channel_id,
                              AnomalyRule::OutOfLimits);
    }
    auto eps_frame = encode_frame(make_pkt(ch_volt, seq_eps, v_volt));
    if (step == 155 || step == 255 || step == 355) {
      // Corrupt CRC on separate frames not coinciding with injected faults.
      eps_frame[18] ^= std::byte{0x55};
      ++injected_crc;
    }
    if (step == 200 || step == 300) {
      wire_frames.push_back(eps_frame);  // original
      wire_frames.push_back(eps_frame);  // duplicate
      ++injected_dup;
    } else {
      wire_frames.push_back(std::move(eps_frame));
    }
    seq_eps = static_cast<uint16_t>((seq_eps + 1U) & orbipulse::protocol::kSeqCountMask);

    // AOCS channel: inject in-limits Z-score spikes (> 5 sigma, below slew limit)
    double v_rw = normal_val(ch_rw);
    if (step >= 100 && step < 450 && (step % 80 == 0)) {
      v_rw = ch_rw.nominal + 250.0;  // ~13 sigma, strictly in [500, 5500], slew 250 << 4000
      expected_faults.emplace(kSc, ch_rw.apid, seq_aocs, ch_rw.channel_id,
                              AnomalyRule::ZScoreSpike);
    }
    wire_frames.push_back(encode_frame(make_pkt(ch_rw, seq_aocs, v_rw)));
    seq_aocs = static_cast<uint16_t>((seq_aocs + 1U) & orbipulse::protocol::kSeqCountMask);

    // Thermal channel: inject in-limits rate-of-change jumps (up and down edge, slew ~22 > 18 C/s)
    double v_temp = normal_val(ch_temp);
    if (step >= 120 && step < 420 && (step % 90 == 0)) {
      v_temp = ch_temp.nominal + 22.0;  // 40.0 C, strictly < 45.0 C limit, slew ~22 > 18
      expected_faults.emplace(kSc, ch_temp.apid, seq_thm, ch_temp.channel_id,
                              AnomalyRule::RateOfChange);
    } else if (step >= 121 && step < 421 && (step % 90 == 1)) {
      expected_faults.emplace(kSc, ch_temp.apid, seq_thm, ch_temp.channel_id,
                              AnomalyRule::RateOfChange);
    }
    wire_frames.push_back(encode_frame(make_pkt(ch_temp, seq_thm, v_temp)));
    seq_thm = static_cast<uint16_t>((seq_thm + 1U) & orbipulse::protocol::kSeqCountMask);

    // RF channel: inject stuck sensor window [220..245], gap at 300..302, OOO pair at 360/361
    double v_snr = normal_val(ch_snr);
    if (step >= 220 && step <= 245) {
      v_snr = 21.125;
      if (step == 239) {
        // 20th identical consecutive reading (220..239 inclusive)
        expected_faults.emplace(kSc, ch_snr.apid, seq_rf, ch_snr.channel_id,
                                AnomalyRule::StuckSensor);
      }
    }
    if (step == 300 || step == 301) {
      if (step == 300) {
        ++injected_gap;
      }
      seq_rf = static_cast<uint16_t>((seq_rf + 1U) & orbipulse::protocol::kSeqCountMask);
      continue;
    }
    if (step == 370) {
      auto f0 = encode_frame(make_pkt(ch_snr, seq_rf, v_snr));
      const uint16_t next_seq =
          static_cast<uint16_t>((seq_rf + 1U) & orbipulse::protocol::kSeqCountMask);
      auto f1 = encode_frame(make_pkt(ch_snr, next_seq, normal_val(ch_snr)));
      wire_frames.push_back(std::move(f1));
      wire_frames.push_back(std::move(f0));
      ++injected_ooo;
      seq_rf = static_cast<uint16_t>((seq_rf + 2U) & orbipulse::protocol::kSeqCountMask);
      continue;
    }
    wire_frames.push_back(encode_frame(make_pkt(ch_snr, seq_rf, v_snr)));
    seq_rf = static_cast<uint16_t>((seq_rf + 1U) & orbipulse::protocol::kSeqCountMask);
  }

  std::mutex sink_mtx;
  std::set<FaultKey> detected_faults;

  orbipulse::pipeline::EngineConfig cfg{};
  cfg.worker_count = 4;
  cfg.sink_batch_size = 64;
  cfg.sink_flush_ms = 20;

  TelemetryEngine engine(cfg, [&](std::span<const ProcessedItem> batch) {
    std::lock_guard<std::mutex> lock(sink_mtx);
    for (const ProcessedItem& item : batch) {
      for (const auto& ev : item.anomalies) {
        detected_faults.emplace(ev.spacecraft_id, ev.apid, ev.seq_count, ev.channel_id, ev.rule);
      }
    }
    return true;
  });

  engine.start();
  for (const auto& frame : wire_frames) {
    while (!engine.submit(frame)) {
      std::this_thread::yield();
    }
  }
  engine.flush_and_wait();
  engine.stop();

  const auto m = engine.metrics().snapshot();

  // Compute exact rule-aligned Precision / Recall / F1.
  // For multi-rule cascade on injected fault packets (e.g., an OOL spike also triggers Z-score
  // and slew rate on the exact same (sc, apid, seq, channel)), count a secondary alert on a
  // known-faulty sample as explained (not a false positive).
  std::set<std::tuple<uint16_t, uint16_t, uint16_t, uint16_t>> faulty_samples;
  for (const auto& k : expected_faults) {
    faulty_samples.emplace(std::get<0>(k), std::get<1>(k), std::get<2>(k), std::get<3>(k));
  }

  uint64_t tp = 0;
  for (const auto& k : expected_faults) {
    if (detected_faults.contains(k)) {
      ++tp;
    }
  }
  uint64_t fp = 0;
  for (const auto& k : detected_faults) {
    if (!expected_faults.contains(k)) {
      const auto sample_key =
          std::make_tuple(std::get<0>(k), std::get<1>(k), std::get<2>(k), std::get<3>(k));
      if (!faulty_samples.contains(sample_key)) {
        ++fp;
      }
    }
  }
  const uint64_t fn = expected_faults.size() - tp;
  const double precision =
      (tp + fp) == 0U ? 1.0 : static_cast<double>(tp) / static_cast<double>(tp + fp);
  const double recall =
      (tp + fn) == 0U ? 1.0 : static_cast<double>(tp) / static_cast<double>(tp + fn);
  const double f1 =
      (precision + recall) == 0.0 ? 0.0 : (2.0 * precision * recall) / (precision + recall);
  const double crc_rate =
      injected_crc == 0U ? 1.0 : static_cast<double>(m.frames_crc_error) / static_cast<double>(injected_crc);
  const double dup_rate =
      injected_dup == 0U ? 1.0 : static_cast<double>(m.seq_duplicates) / static_cast<double>(injected_dup);
  const double gap_rate =
      injected_gap == 0U ? 1.0 : static_cast<double>(m.seq_gaps) / static_cast<double>(injected_gap);
  const double ooo_rate =
      injected_ooo == 0U ? 1.0 : static_cast<double>(m.seq_out_of_order) / static_cast<double>(injected_ooo);

  std::cout << std::fixed << std::setprecision(4)
            << "=== orbipulse Automated Evaluation ===\n"
            << "Frames received : " << m.frames_received << "\n"
            << "Frames decoded  : " << m.frames_decoded << "\n"
            << "Expected faults : " << expected_faults.size() << " (TP=" << tp << ", FN=" << fn
            << ", FP=" << fp << ")\n"
            << "Precision       : " << precision << "\n"
            << "Recall          : " << recall << "\n"
            << "F1              : " << f1 << "\n"
            << "CRC rejection   : " << m.frames_crc_error << "/" << injected_crc << " ("
            << (crc_rate * 100.0) << "%)\n"
            << "Dup suppression : " << m.seq_duplicates << "/" << injected_dup << " ("
            << (dup_rate * 100.0) << "%)\n"
            << "Gap detection   : " << m.seq_gaps << "/" << injected_gap << " ("
            << (gap_rate * 100.0) << "%)\n"
            << "OOO detection   : " << m.seq_out_of_order << "/" << injected_ooo << " ("
            << (ooo_rate * 100.0) << "%)\n"
            << "Ring drops      : ingest=" << m.ring_drops_ingest
            << " output=" << m.ring_drops_output << "\n";

  const bool passed = (precision >= 0.98) && (recall >= 0.98) && (f1 >= 0.98) &&
                      (m.frames_crc_error == injected_crc) && (m.seq_duplicates == injected_dup) &&
                      (m.seq_gaps >= injected_gap) && (m.seq_out_of_order >= injected_ooo) &&
                      (m.ring_drops_ingest == 0U) && (m.ring_drops_output == 0U);

  if (!passed) {
    std::cerr << "EVAL FAILED: one or more quality gates were not met.\n";
    return 1;
  }
  std::cout << "EVAL PASSED: all quality gates satisfied.\n";
  return 0;
}
