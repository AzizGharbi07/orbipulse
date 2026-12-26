#include "orbipulse/protocol/ccsds.hpp"

#include <bit>
#include <cmath>

#include "orbipulse/protocol/crc16.hpp"

namespace orbipulse::protocol {

namespace {

inline uint8_t read_u8(std::span<const std::byte> buf, std::size_t offset) noexcept {
  return std::to_integer<uint8_t>(buf[offset]);
}

inline uint16_t read_be16(std::span<const std::byte> buf, std::size_t offset) noexcept {
  const auto hi = static_cast<uint16_t>(read_u8(buf, offset));
  const auto lo = static_cast<uint16_t>(read_u8(buf, offset + 1));
  return static_cast<uint16_t>(static_cast<uint16_t>(hi << 8U) | lo);
}

inline uint32_t read_be32(std::span<const std::byte> buf, std::size_t offset) noexcept {
  return (static_cast<uint32_t>(read_u8(buf, offset)) << 24U) |
         (static_cast<uint32_t>(read_u8(buf, offset + 1)) << 16U) |
         (static_cast<uint32_t>(read_u8(buf, offset + 2)) << 8U) |
         static_cast<uint32_t>(read_u8(buf, offset + 3));
}

inline uint64_t read_be64(std::span<const std::byte> buf, std::size_t offset) noexcept {
  const auto hi = static_cast<uint64_t>(read_be32(buf, offset));
  const auto lo = static_cast<uint64_t>(read_be32(buf, offset + 4));
  return (hi << 32U) | lo;
}

inline void write_u8(std::span<std::byte> buf, std::size_t offset, uint8_t value) noexcept {
  buf[offset] = static_cast<std::byte>(value);
}

inline void write_be16(std::span<std::byte> buf, std::size_t offset, uint16_t value) noexcept {
  write_u8(buf, offset, static_cast<uint8_t>((value >> 8U) & 0xFFU));
  write_u8(buf, offset + 1, static_cast<uint8_t>(value & 0xFFU));
}

inline void write_be32(std::span<std::byte> buf, std::size_t offset, uint32_t value) noexcept {
  write_u8(buf, offset, static_cast<uint8_t>((value >> 24U) & 0xFFU));
  write_u8(buf, offset + 1, static_cast<uint8_t>((value >> 16U) & 0xFFU));
  write_u8(buf, offset + 2, static_cast<uint8_t>((value >> 8U) & 0xFFU));
  write_u8(buf, offset + 3, static_cast<uint8_t>(value & 0xFFU));
}

inline void write_be64(std::span<std::byte> buf, std::size_t offset, uint64_t value) noexcept {
  write_be32(buf, offset, static_cast<uint32_t>((value >> 32U) & 0xFFFFFFFFU));
  write_be32(buf, offset + 4, static_cast<uint32_t>(value & 0xFFFFFFFFU));
}

inline DecodeResult make_error(DecodeError err) noexcept {
  return DecodeResult{.packet = std::nullopt, .error = err};
}

}  // namespace

std::string_view to_string(DecodeError err) noexcept {
  switch (err) {
    case DecodeError::Truncated:
      return "truncated";
    case DecodeError::Oversized:
      return "oversized";
    case DecodeError::InvalidVersion:
      return "invalid_version";
    case DecodeError::UnsupportedPacketType:
      return "unsupported_packet_type";
    case DecodeError::MissingSecondaryHeader:
      return "missing_secondary_header";
    case DecodeError::LengthMismatch:
      return "length_mismatch";
    case DecodeError::InvalidSampleCount:
      return "invalid_sample_count";
    case DecodeError::NonFiniteFloat:
      return "non_finite_float";
    case DecodeError::CrcMismatch:
      return "crc_mismatch";
  }
  return "unknown";
}

std::size_t encode_packet(const TelemetryPacket& packet, std::span<std::byte> out_buffer) noexcept {
  if (packet.sample_count == 0 || packet.sample_count > kMaxSamplesPerPacket) {
    return 0;
  }

  const std::size_t total_size =
      kPrimaryHeaderSize + kSecondaryHeaderSize + kPayloadHeaderSize +
      (static_cast<std::size_t>(packet.sample_count) * kSampleWireSize) + kCrcTrailerSize;
  if (out_buffer.size() < total_size) {
    return 0;
  }

  const uint16_t packet_id = static_cast<uint16_t>(
      ((static_cast<uint32_t>(packet.version) & 0x07U) << 13U) |
      ((static_cast<uint32_t>(packet.packet_type) & 0x01U) << 12U) |
      ((packet.secondary_header_flag ? 1U : 0U) << 11U) | (static_cast<uint32_t>(packet.apid) & kApidMask));
  const uint16_t seq_ctrl = static_cast<uint16_t>(
      ((static_cast<uint32_t>(packet.seq_flags) & 0x03U) << 14U) |
      (static_cast<uint32_t>(packet.seq_count) & kSeqCountMask));
  // CCSDS 133.0-B-2: Packet Data Length = (number of octets after primary header) - 1.
  const auto data_len = static_cast<uint16_t>((total_size - kPrimaryHeaderSize) - 1U);

  write_be16(out_buffer, 0, packet_id);
  write_be16(out_buffer, 2, seq_ctrl);
  write_be16(out_buffer, 4, data_len);

  write_be64(out_buffer, 6, packet.timestamp_us);
  write_be16(out_buffer, 14, packet.spacecraft_id);
  write_u8(out_buffer, 16, packet.subsystem_id);
  write_u8(out_buffer, 17, packet.sample_count);

  std::size_t offset = kPrimaryHeaderSize + kSecondaryHeaderSize + kPayloadHeaderSize;
  for (std::size_t i = 0; i < packet.sample_count; ++i) {
    const TelemetrySample& sample = packet.samples[i];
    write_be16(out_buffer, offset, sample.channel_id);
    write_be32(out_buffer, offset + 2, std::bit_cast<uint32_t>(sample.value));
    write_u8(out_buffer, offset + 6, sample.quality_flags);
    offset += kSampleWireSize;
  }

  const uint16_t crc = crc16_ccitt_false(out_buffer.first(offset));
  write_be16(out_buffer, offset, crc);
  return total_size;
}

DecodeResult decode_packet(std::span<const std::byte> frame) noexcept {
  if (frame.size() < kMinFrameSize) {
    return make_error(DecodeError::Truncated);
  }
  if (frame.size() > kMaxFrameSize) {
    return make_error(DecodeError::Oversized);
  }

  const uint16_t packet_id = read_be16(frame, 0);
  const auto version = static_cast<uint8_t>((packet_id >> 13U) & 0x07U);
  if (version != 0U) {
    return make_error(DecodeError::InvalidVersion);
  }
  const auto packet_type = static_cast<uint8_t>((packet_id >> 12U) & 0x01U);
  if (packet_type != 0U) {
    return make_error(DecodeError::UnsupportedPacketType);
  }
  const bool sec_hdr_flag = ((packet_id >> 11U) & 0x01U) != 0U;
  if (!sec_hdr_flag) {
    return make_error(DecodeError::MissingSecondaryHeader);
  }

  const uint16_t data_len = read_be16(frame, 4);
  const std::size_t expected_total = kPrimaryHeaderSize + static_cast<std::size_t>(data_len) + 1U;
  if (expected_total != frame.size()) {
    return make_error(DecodeError::LengthMismatch);
  }

  const std::size_t crc_offset = frame.size() - kCrcTrailerSize;
  const uint16_t wire_crc = read_be16(frame, crc_offset);
  const uint16_t computed_crc = crc16_ccitt_false(frame.first(crc_offset));
  if (wire_crc != computed_crc) {
    return make_error(DecodeError::CrcMismatch);
  }

  const uint8_t sample_count = read_u8(frame, 17);
  if (sample_count == 0U || sample_count > kMaxSamplesPerPacket) {
    return make_error(DecodeError::InvalidSampleCount);
  }

  const std::size_t expected_by_samples =
      kPrimaryHeaderSize + kSecondaryHeaderSize + kPayloadHeaderSize +
      (static_cast<std::size_t>(sample_count) * kSampleWireSize) + kCrcTrailerSize;
  if (expected_by_samples != frame.size()) {
    return make_error(DecodeError::LengthMismatch);
  }

  TelemetryPacket pkt{};
  pkt.version = version;
  pkt.packet_type = packet_type;
  pkt.secondary_header_flag = sec_hdr_flag;
  pkt.apid = static_cast<uint16_t>(packet_id & kApidMask);
  const uint16_t seq_ctrl = read_be16(frame, 2);
  pkt.seq_flags = static_cast<uint8_t>((seq_ctrl >> 14U) & 0x03U);
  pkt.seq_count = static_cast<uint16_t>(seq_ctrl & kSeqCountMask);
  pkt.timestamp_us = read_be64(frame, 6);
  pkt.spacecraft_id = read_be16(frame, 14);
  pkt.subsystem_id = read_u8(frame, 16);
  pkt.sample_count = sample_count;
  pkt.crc16 = wire_crc;

  std::size_t offset = kPrimaryHeaderSize + kSecondaryHeaderSize + kPayloadHeaderSize;
  for (std::size_t i = 0; i < sample_count; ++i) {
    const uint16_t channel_id = read_be16(frame, offset);
    const float value = std::bit_cast<float>(read_be32(frame, offset + 2));
    if (!std::isfinite(value)) {
      return make_error(DecodeError::NonFiniteFloat);
    }
    const uint8_t quality = read_u8(frame, offset + 6);
    pkt.samples[i] = TelemetrySample{
        .channel_id = channel_id,
        .value = value,
        .quality_flags = quality,
    };
    offset += kSampleWireSize;
  }

  return DecodeResult{.packet = pkt, .error = std::nullopt};
}

uint16_t peek_apid(std::span<const std::byte> frame) noexcept {
  if (frame.size() < 2) {
    return 0;
  }
  return static_cast<uint16_t>(read_be16(frame, 0) & kApidMask);
}

std::optional<uint16_t> peek_spacecraft_id(std::span<const std::byte> frame) noexcept {
  if (frame.size() < 16) {
    return std::nullopt;
  }
  return read_be16(frame, 14);
}

}  // namespace orbipulse::protocol
