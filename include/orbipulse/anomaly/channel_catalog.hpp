#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace orbipulse::anomaly {

struct SpacecraftSpec {
  uint16_t id{0};
  std::string_view name;
};

struct ChannelSpec {
  uint16_t channel_id{0};
  uint16_t apid{0};
  uint8_t subsystem_id{0};
  std::string_view name;
  std::string_view unit;
  double nominal{0.0};
  double min_limit{0.0};
  double max_limit{0.0};
  double max_slew_rate{0.0};  // units per second
  double stddev_floor{0.05};
  double noise_sigma{0.1};
  uint32_t stuck_threshold{20};
};

std::span<const SpacecraftSpec> default_spacecraft() noexcept;
std::span<const ChannelSpec> default_channels() noexcept;
const ChannelSpec* find_channel(uint16_t channel_id) noexcept;
std::string_view spacecraft_name(uint16_t spacecraft_id) noexcept;

}  // namespace orbipulse::anomaly
