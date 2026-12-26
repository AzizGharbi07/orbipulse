#include "orbipulse/anomaly/detector.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace orbipulse::anomaly {

std::string_view to_string(AnomalyRule rule) noexcept {
  switch (rule) {
    case AnomalyRule::OutOfLimits:
      return "OUT_OF_LIMITS";
    case AnomalyRule::ZScoreSpike:
      return "ZSCORE_SPIKE";
    case AnomalyRule::RateOfChange:
      return "RATE_OF_CHANGE";
    case AnomalyRule::StuckSensor:
      return "STUCK_SENSOR";
  }
  return "UNKNOWN";
}

std::string_view to_string(Severity severity) noexcept {
  switch (severity) {
    case Severity::Warning:
      return "WARNING";
    case Severity::Critical:
      return "CRITICAL";
  }
  return "WARNING";
}

void AnomalyDetector::RollingState::push_baseline(double val) noexcept {
  if (count == DetectorConfig::kWindowSize) {
    const double old = ring[head];
    sum -= old;
    sum_sq -= old * old;
  } else {
    ++count;
  }
  ring[head] = val;
  sum += val;
  sum_sq += val * val;
  head = (head + 1U) % DetectorConfig::kWindowSize;
}

double AnomalyDetector::RollingState::mean() const noexcept {
  if (count == 0U) {
    return 0.0;
  }
  return sum / static_cast<double>(count);
}

double AnomalyDetector::RollingState::stddev(double floor) const noexcept {
  if (count < 2U) {
    return floor;
  }
  const double m = mean();
  const double variance = std::max(0.0, (sum_sq / static_cast<double>(count)) - (m * m));
  return std::max(floor, std::sqrt(variance));
}

std::string AnomalyDetector::build_event_key(uint16_t spacecraft_id, uint16_t apid,
                                             uint16_t seq_count, uint16_t channel_id,
                                             AnomalyRule rule) {
  std::ostringstream oss;
  oss << spacecraft_id << ':' << apid << ':' << seq_count << ':' << channel_id << ':'
      << to_string(rule);
  return oss.str();
}

void AnomalyDetector::evaluate(const protocol::TelemetryPacket& packet,
                               const protocol::TelemetrySample& sample,
                               std::vector<AnomalyEvent>& out_events) {
  const ChannelSpec* spec = find_channel(sample.channel_id);
  if (spec == nullptr) {
    return;
  }

  const uint32_t key = make_key(packet.spacecraft_id, sample.channel_id);
  RollingState& state = states_[key];
  const double value = static_cast<double>(sample.value);
  bool contaminate_baseline = false;

  // 1. Hard engineering limits check (OUT_OF_LIMITS).
  if (value < spec->min_limit || value > spec->max_limit) {
    contaminate_baseline = true;
    const double bound = (value < spec->min_limit) ? spec->min_limit : spec->max_limit;
    out_events.push_back(AnomalyEvent{
        .event_key = build_event_key(packet.spacecraft_id, packet.apid, packet.seq_count,
                                     sample.channel_id, AnomalyRule::OutOfLimits),
        .spacecraft_id = packet.spacecraft_id,
        .apid = packet.apid,
        .seq_count = packet.seq_count,
        .channel_id = sample.channel_id,
        .detected_at_us = packet.timestamp_us,
        .rule = AnomalyRule::OutOfLimits,
        .severity = Severity::Critical,
        .value = value,
        .score = std::abs(value - bound),
        .threshold = bound,
        .message = std::string(spec->name) + " exceeded engineering limit",
    });
  }

  // 2. Rolling Z-score spike check against prior clean baseline.
  if (state.count >= config_.min_zscore_samples) {
    const double z = std::abs(value - state.mean()) / state.stddev(spec->stddev_floor);
    if (z > config_.zscore_warning) {
      const bool critical = z > config_.zscore_critical;
      if (critical) {
        contaminate_baseline = true;
      }
      out_events.push_back(AnomalyEvent{
          .event_key = build_event_key(packet.spacecraft_id, packet.apid, packet.seq_count,
                                       sample.channel_id, AnomalyRule::ZScoreSpike),
          .spacecraft_id = packet.spacecraft_id,
          .apid = packet.apid,
          .seq_count = packet.seq_count,
          .channel_id = sample.channel_id,
          .detected_at_us = packet.timestamp_us,
          .rule = AnomalyRule::ZScoreSpike,
          .severity = critical ? Severity::Critical : Severity::Warning,
          .value = value,
          .score = z,
          .threshold = critical ? config_.zscore_critical : config_.zscore_warning,
          .message = std::string(spec->name) + " z-score spike",
      });
    }
  }

  // 3. Rate-of-change (slew rate) and stuck-sensor checks.
  if (state.has_last) {
    if (packet.timestamp_us > state.last_ts_us) {
      const double dt_sec =
          static_cast<double>(packet.timestamp_us - state.last_ts_us) / 1'000'000.0;
      const double slew = std::abs(value - state.last_value) / dt_sec;
      if (slew > spec->max_slew_rate) {
        contaminate_baseline = true;
        out_events.push_back(AnomalyEvent{
            .event_key = build_event_key(packet.spacecraft_id, packet.apid, packet.seq_count,
                                         sample.channel_id, AnomalyRule::RateOfChange),
            .spacecraft_id = packet.spacecraft_id,
            .apid = packet.apid,
            .seq_count = packet.seq_count,
            .channel_id = sample.channel_id,
            .detected_at_us = packet.timestamp_us,
            .rule = AnomalyRule::RateOfChange,
            .severity = Severity::Warning,
            .value = value,
            .score = slew,
            .threshold = spec->max_slew_rate,
            .message = std::string(spec->name) + " slew rate exceeded",
        });
      }
    }

    if (std::abs(value - state.last_value) <= config_.stuck_epsilon) {
      ++state.identical_streak;
      if (state.identical_streak >= spec->stuck_threshold && !state.stuck_reported) {
        state.stuck_reported = true;
        out_events.push_back(AnomalyEvent{
            .event_key = build_event_key(packet.spacecraft_id, packet.apid, packet.seq_count,
                                         sample.channel_id, AnomalyRule::StuckSensor),
            .spacecraft_id = packet.spacecraft_id,
            .apid = packet.apid,
            .seq_count = packet.seq_count,
            .channel_id = sample.channel_id,
            .detected_at_us = packet.timestamp_us,
            .rule = AnomalyRule::StuckSensor,
            .severity = Severity::Warning,
            .value = value,
            .score = static_cast<double>(state.identical_streak),
            .threshold = static_cast<double>(spec->stuck_threshold),
            .message = std::string(spec->name) + " sensor reading appears frozen",
        });
      }
    } else {
      state.identical_streak = 1U;
      state.stuck_reported = false;
    }
  } else {
    state.identical_streak = 1U;
    state.stuck_reported = false;
  }

  // Update last observation for slew/stuck tracking (only advance forward in time).
  if (!state.has_last || packet.timestamp_us >= state.last_ts_us) {
    state.has_last = true;
    state.last_value = value;
    state.last_ts_us = packet.timestamp_us;
  }

  // Keep rolling baseline clean from extreme outliers so faults don't mask future faults.
  if (!contaminate_baseline) {
    state.push_baseline(value);
  }
}

}  // namespace orbipulse::anomaly
