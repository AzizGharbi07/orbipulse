#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace orbipulse::protocol {

inline constexpr std::size_t kPrimaryHeaderSize = 6;
inline constexpr std::size_t kSecondaryHeaderSize = 8;
inline constexpr std::size_t kPayloadHeaderSize = 4;
inline constexpr std::size_t kSampleWireSize = 7;
inline constexpr std::size_t kCrcTrailerSize = 2;
inline constexpr std::size_t kMaxSamplesPerPacket = 16;
inline constexpr std::size_t kMinFrameSize =
    kPrimaryHeaderSize + kSecondaryHeaderSize + kPayloadHeaderSize + kSampleWireSize + kCrcTrailerSize;
inline constexpr std::size_t kMaxFrameSize =
    kPrimaryHeaderSize + kSecondaryHeaderSize + kPayloadHeaderSize +
    (kMaxSamplesPerPacket * kSampleWireSize) + kCrcTrailerSize;
inline constexpr uint16_t kSeqCountMask = 0x3FFFU;
inline constexpr uint16_t kApidMask = 0x07FFU;
inline constexpr uint8_t kSeqFlagsStandalone = 0x03U;

enum class DecodeError : uint8_t {
  Truncated,
  Oversized,
  InvalidVersion,
  UnsupportedPacketType,
  MissingSecondaryHeader,
  LengthMismatch,
  InvalidSampleCount,
  NonFiniteFloat,
  CrcMismatch,
};

std::string_view to_string(DecodeError err) noexcept;

struct TelemetrySample {
  uint16_t channel_id{0};
  float value{0.0F};
  uint8_t quality_flags{0};
};

struct TelemetryPacket {
  uint8_t version{0};
  uint8_t packet_type{0};
  bool secondary_header_flag{true};
  uint16_t apid{0};
  uint8_t seq_flags{kSeqFlagsStandalone};
  uint16_t seq_count{0};
  uint64_t timestamp_us{0};
  uint16_t spacecraft_id{0};
  uint8_t subsystem_id{0};
  uint8_t sample_count{0};
  std::array<TelemetrySample, kMaxSamplesPerPacket> samples{};
  uint16_t crc16{0};
};

struct DecodeResult {
  std::optional<TelemetryPacket> packet;
  std::optional<DecodeError> error;

  [[nodiscard]] bool ok() const noexcept { return packet.has_value() && !error.has_value(); }
};

/// Encodes a telemetry packet into a big-endian CCSDS 133.0-B-2 wire frame with CRC-16.
/// Returns the number of bytes written, or 0 if sample_count is invalid or out_buffer is too small.
std::size_t encode_packet(const TelemetryPacket& packet, std::span<std::byte> out_buffer) noexcept;

/// Decodes and validates a big-endian CCSDS binary frame. Never throws or uses reinterpret_cast.
DecodeResult decode_packet(std::span<const std::byte> frame) noexcept;

/// Best-effort peek of the 11-bit APID for shard routing before full decode.
uint16_t peek_apid(std::span<const std::byte> frame) noexcept;

/// Best-effort peek of the spacecraft ID (bytes 14..15) for shard routing before full decode.
std::optional<uint16_t> peek_spacecraft_id(std::span<const std::byte> frame) noexcept;

}  // namespace orbipulse::protocol
