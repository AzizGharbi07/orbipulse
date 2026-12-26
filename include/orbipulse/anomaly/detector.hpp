#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "orbipulse/anomaly/channel_catalog.hpp"
#include "orbipulse/protocol/ccsds.hpp"

namespace orbipulse::anomaly {

enum class AnomalyRule : uint8_t {
  OutOfLimits,
  ZScoreSpike,
  RateOfChange,
  StuckSensor,
};

enum class Severity : uint8_t {
  Warning,
  Critical,
};

std::string_view to_string(AnomalyRule rule) noexcept;
std::string_view to_string(Severity severity) noexcept;

struct AnomalyEvent {
  std::string event_key;
  uint16_t spacecraft_id{0};
  uint16_t apid{0};
  uint16_t seq_count{0};
  uint16_t channel_id{0};
  uint64_t detected_at_us{0};
  AnomalyRule rule{AnomalyRule::OutOfLimits};
  Severity severity{Severity::Warning};
  double value{0.0};
  double score{0.0};
  double threshold{0.0};
  std::string message;
};

struct DetectorConfig {
  static constexpr std::size_t kWindowSize = 64;
  std::size_t min_zscore_samples{16};
  double zscore_warning{3.5};
  double zscore_critical{5.0};
  double stuck_epsilon{1e-5};
};

/// Real-time per-(spacecraft_id, channel_id) rolling anomaly detector.
/// Evaluates OUT_OF_LIMITS, ZSCORE_SPIKE, RATE_OF_CHANGE, and STUCK_SENSOR.
class AnomalyDetector {
 public:
  explicit AnomalyDetector(DetectorConfig config = {}) : config_(config) {}

  void evaluate(const protocol::TelemetryPacket& packet,
                const protocol::TelemetrySample& sample,
                std::vector<AnomalyEvent>& out_events);

  void reset() noexcept { states_.clear(); }

 private:
  struct RollingState {
    std::array<double, DetectorConfig::kWindowSize> ring{};
    std::size_t head{0};
    std::size_t count{0};
    double sum{0.0};
    double sum_sq{0.0};
    bool has_last{false};
    double last_value{0.0};
    uint64_t last_ts_us{0};
    uint32_t identical_streak{0};
    bool stuck_reported{false};

    void push_baseline(double val) noexcept;
    [[nodiscard]] double mean() const noexcept;
    [[nodiscard]] double stddev(double floor) const noexcept;
  };

  static constexpr uint32_t make_key(uint16_t spacecraft_id, uint16_t channel_id) noexcept {
    return (static_cast<uint32_t>(spacecraft_id) << 16U) | static_cast<uint32_t>(channel_id);
  }

  static std::string build_event_key(uint16_t spacecraft_id, uint16_t apid, uint16_t seq_count,
                                     uint16_t channel_id, AnomalyRule rule);

  DetectorConfig config_{};
  std::unordered_map<uint32_t, RollingState> states_;
};

}  // namespace orbipulse::anomaly
