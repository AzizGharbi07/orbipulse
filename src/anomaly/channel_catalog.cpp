#include "orbipulse/anomaly/channel_catalog.hpp"

#include <array>

namespace orbipulse::anomaly {

namespace {

constexpr std::array<SpacecraftSpec, 2> kSpacecraft{{
    {.id = 0x0E5AU, .name = "ESOC-SAT-1"},
    {.id = 0x0E5BU, .name = "EUMET-MET-2"},
}};

// Realistic EPS, AOCS, Thermal, and RF telemetry channels.
constexpr std::array<ChannelSpec, 8> kChannels{{
    {.channel_id = 1001U,
     .apid = 0x101U,
     .subsystem_id = 1U,
     .name = "eps_bus_voltage",
     .unit = "V",
     .nominal = 28.0,
     .min_limit = 24.0,
     .max_limit = 32.0,
     .max_slew_rate = 12.0,
     .stddev_floor = 0.08,
     .noise_sigma = 0.12,
     .stuck_threshold = 20U},
    {.channel_id = 1002U,
     .apid = 0x101U,
     .subsystem_id = 1U,
     .name = "eps_solar_current",
     .unit = "A",
     .nominal = 9.5,
     .min_limit = 0.0,
     .max_limit = 18.0,
     .max_slew_rate = 25.0,
     .stddev_floor = 0.10,
     .noise_sigma = 0.15,
     .stuck_threshold = 20U},
    {.channel_id = 2001U,
     .apid = 0x102U,
     .subsystem_id = 2U,
     .name = "aocs_rw_rpm",
     .unit = "rpm",
     .nominal = 3000.0,
     .min_limit = 500.0,
     .max_limit = 5500.0,
     .max_slew_rate = 4000.0,
     .stddev_floor = 12.0,
     .noise_sigma = 18.0,
     .stuck_threshold = 20U},
    {.channel_id = 2002U,
     .apid = 0x102U,
     .subsystem_id = 2U,
     .name = "aocs_star_tracker_err",
     .unit = "arcsec",
     .nominal = 10.0,
     .min_limit = 0.0,
     .max_limit = 50.0,
     .max_slew_rate = 80.0,
     .stddev_floor = 0.3,
     .noise_sigma = 0.4,
     .stuck_threshold = 20U},
    {.channel_id = 3001U,
     .apid = 0x103U,
     .subsystem_id = 3U,
     .name = "thm_battery_temp",
     .unit = "C",
     .nominal = 18.0,
     .min_limit = -10.0,
     .max_limit = 45.0,
     .max_slew_rate = 18.0,
     .stddev_floor = 0.15,
     .noise_sigma = 0.2,
     .stuck_threshold = 20U},
    {.channel_id = 3002U,
     .apid = 0x103U,
     .subsystem_id = 3U,
     .name = "thm_optic_temp",
     .unit = "C",
     .nominal = 5.0,
     .min_limit = -30.0,
     .max_limit = 35.0,
     .max_slew_rate = 15.0,
     .stddev_floor = 0.15,
     .noise_sigma = 0.2,
     .stuck_threshold = 20U},
    {.channel_id = 4001U,
     .apid = 0x104U,
     .subsystem_id = 4U,
     .name = "rf_sband_snr",
     .unit = "dB",
     .nominal = 21.0,
     .min_limit = 6.0,
     .max_limit = 35.0,
     .max_slew_rate = 30.0,
     .stddev_floor = 0.2,
     .noise_sigma = 0.25,
     .stuck_threshold = 20U},
    {.channel_id = 4002U,
     .apid = 0x104U,
     .subsystem_id = 4U,
     .name = "rf_pa_temp",
     .unit = "C",
     .nominal = 32.0,
     .min_limit = -15.0,
     .max_limit = 65.0,
     .max_slew_rate = 20.0,
     .stddev_floor = 0.2,
     .noise_sigma = 0.25,
     .stuck_threshold = 20U},
}};

}  // namespace

std::span<const SpacecraftSpec> default_spacecraft() noexcept {
  return kSpacecraft;
}

std::span<const ChannelSpec> default_channels() noexcept {
  return kChannels;
}

const ChannelSpec* find_channel(uint16_t channel_id) noexcept {
  for (const ChannelSpec& ch : kChannels) {
    if (ch.channel_id == channel_id) {
      return &ch;
    }
  }
  return nullptr;
}

std::string_view spacecraft_name(uint16_t spacecraft_id) noexcept {
  for (const SpacecraftSpec& sc : kSpacecraft) {
    if (sc.id == spacecraft_id) {
      return sc.name;
    }
  }
  return "UNKNOWN";
}

}  // namespace orbipulse::anomaly
