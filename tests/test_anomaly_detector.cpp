#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

#include "orbipulse/anomaly/detector.hpp"

using orbipulse::anomaly::AnomalyDetector;
using orbipulse::anomaly::AnomalyEvent;
using orbipulse::anomaly::AnomalyRule;
using orbipulse::anomaly::Severity;
using orbipulse::protocol::TelemetryPacket;
using orbipulse::protocol::TelemetrySample;

namespace {

TelemetryPacket make_pkt(uint16_t apid, uint16_t seq, uint64_t ts_us, uint16_t ch, float val) {
  TelemetryPacket p{};
  p.apid = apid;
  p.seq_count = seq;
  p.timestamp_us = ts_us;
  p.spacecraft_id = 0x0E5AU;
  p.subsystem_id = 1U;
  p.sample_count = 1U;
  p.samples[0] = TelemetrySample{.channel_id = ch, .value = val, .quality_flags = 0U};
  return p;
}

bool has_rule(const std::vector<AnomalyEvent>& events, AnomalyRule rule) {
  return std::any_of(events.begin(), events.end(),
                     [rule](const AnomalyEvent& e) { return e.rule == rule; });
}

}  // namespace

TEST_CASE("AnomalyDetector flags OUT_OF_LIMITS as CRITICAL with deterministic event_key",
          "[anomaly]") {
  AnomalyDetector detector;
  std::vector<AnomalyEvent> events;
  const TelemetryPacket pkt = make_pkt(0x101U, 7U, 1'000'000ULL, 1001U, 34.5F);
  detector.evaluate(pkt, pkt.samples[0], events);

  REQUIRE(events.size() == 1U);
  REQUIRE(events[0].rule == AnomalyRule::OutOfLimits);
  REQUIRE(events[0].severity == Severity::Critical);
  REQUIRE(events[0].event_key == "3674:257:7:1001:OUT_OF_LIMITS");
}

TEST_CASE("AnomalyDetector flags ZSCORE_SPIKE without polluting baseline", "[anomaly]") {
  AnomalyDetector detector;
  std::vector<AnomalyEvent> events;
  uint64_t ts = 1'000'000ULL;
  for (uint16_t i = 0; i < 30; ++i) {
    const float v = 3000.0F + ((i % 2U == 0U) ? 10.0F : -10.0F);
    const auto p = make_pkt(0x102U, i, ts, 2001U, v);
    detector.evaluate(p, p.samples[0], events);
    ts += 1'000'000ULL;
  }
  REQUIRE(events.empty());

  const auto spike = make_pkt(0x102U, 30, ts, 2001U, 3200.0F);
  detector.evaluate(spike, spike.samples[0], events);
  REQUIRE(has_rule(events, AnomalyRule::ZScoreSpike));
}

TEST_CASE("AnomalyDetector flags RATE_OF_CHANGE and STUCK_SENSOR", "[anomaly]") {
  AnomalyDetector detector;
  std::vector<AnomalyEvent> events;

  const auto p0 = make_pkt(0x103U, 0, 1'000'000ULL, 3001U, 18.0F);
  const auto p1 = make_pkt(0x103U, 1, 2'000'000ULL, 3001U, 39.0F);  // 21 C/s > 18 C/s
  detector.evaluate(p0, p0.samples[0], events);
  detector.evaluate(p1, p1.samples[0], events);
  REQUIRE(has_rule(events, AnomalyRule::RateOfChange));

  events.clear();
  uint64_t ts = 1'000'000ULL;
  for (uint16_t i = 0; i < 22; ++i) {
    const auto p = make_pkt(0x104U, i, ts, 4001U, 21.125F);
    detector.evaluate(p, p.samples[0], events);
    ts += 1'000'000ULL;
  }
  REQUIRE(has_rule(events, AnomalyRule::StuckSensor));
  REQUIRE(events.size() == 1U);  // Reported once per stuck streak
}
