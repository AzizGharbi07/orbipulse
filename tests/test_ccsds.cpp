#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <limits>
#include <span>

#include "orbipulse/protocol/ccsds.hpp"
#include "orbipulse/protocol/crc16.hpp"

namespace {

using orbipulse::protocol::DecodeError;
using orbipulse::protocol::TelemetryPacket;
using orbipulse::protocol::TelemetrySample;

TelemetryPacket make_sample_packet() {
  TelemetryPacket pkt{};
  pkt.apid = 0x101U;
  pkt.seq_count = 42U;
  pkt.timestamp_us = 1766750000123456ULL;
  pkt.spacecraft_id = 0x0E5AU;
  pkt.subsystem_id = 1U;
  pkt.sample_count = 2U;
  pkt.samples[0] = TelemetrySample{.channel_id = 1001U, .value = 28.45F, .quality_flags = 0U};
  pkt.samples[1] = TelemetrySample{.channel_id = 1002U, .value = 11.25F, .quality_flags = 1U};
  return pkt;
}

void patch_crc(std::span<std::byte> frame) {
  const std::size_t crc_pos = frame.size() - orbipulse::protocol::kCrcTrailerSize;
  const uint16_t crc = orbipulse::protocol::crc16_ccitt_false(frame.first(crc_pos));
  frame[crc_pos] = static_cast<std::byte>((crc >> 8U) & 0xFFU);
  frame[crc_pos + 1] = static_cast<std::byte>(crc & 0xFFU);
}

}  // namespace

TEST_CASE("CCSDS encode/decode round-trip preserves all fields", "[ccsds]") {
  const TelemetryPacket orig = make_sample_packet();
  std::array<std::byte, orbipulse::protocol::kMaxFrameSize> buf{};
  const std::size_t written = orbipulse::protocol::encode_packet(orig, buf);
  REQUIRE(written == 34U);

  const auto frame = std::span<const std::byte>(buf.data(), written);
  REQUIRE(orbipulse::protocol::peek_apid(frame) == 0x101U);
  REQUIRE(orbipulse::protocol::peek_spacecraft_id(frame) == 0x0E5AU);

  const auto decoded = orbipulse::protocol::decode_packet(frame);
  REQUIRE(decoded.ok());
  REQUIRE(decoded.packet->version == 0U);
  REQUIRE(decoded.packet->packet_type == 0U);
  REQUIRE(decoded.packet->secondary_header_flag);
  REQUIRE(decoded.packet->apid == 0x101U);
  REQUIRE(decoded.packet->seq_count == 42U);
  REQUIRE(decoded.packet->timestamp_us == 1766750000123456ULL);
  REQUIRE(decoded.packet->spacecraft_id == 0x0E5AU);
  REQUIRE(decoded.packet->subsystem_id == 1U);
  REQUIRE(decoded.packet->sample_count == 2U);
  REQUIRE(decoded.packet->samples[0].channel_id == 1001U);
  REQUIRE(decoded.packet->samples[0].value == Catch::Approx(28.45F));
  REQUIRE(decoded.packet->samples[1].channel_id == 1002U);
  REQUIRE(decoded.packet->samples[1].value == Catch::Approx(11.25F));
  REQUIRE(decoded.packet->samples[1].quality_flags == 1U);
}

TEST_CASE("CCSDS decoder rejects malformed frames with typed errors", "[ccsds]") {
  const TelemetryPacket orig = make_sample_packet();
  std::array<std::byte, orbipulse::protocol::kMaxFrameSize> buf{};
  const std::size_t written = orbipulse::protocol::encode_packet(orig, buf);
  const auto valid_span = std::span<std::byte>(buf.data(), written);

  SECTION("truncated frame") {
    const auto res = orbipulse::protocol::decode_packet(valid_span.first(10));
    REQUIRE_FALSE(res.ok());
    REQUIRE(res.error == DecodeError::Truncated);
  }

  SECTION("oversized frame") {
    std::array<std::byte, orbipulse::protocol::kMaxFrameSize + 1> big{};
    const auto res = orbipulse::protocol::decode_packet(big);
    REQUIRE_FALSE(res.ok());
    REQUIRE(res.error == DecodeError::Oversized);
  }

  SECTION("invalid version") {
    valid_span[0] |= std::byte{0x20};
    const auto res = orbipulse::protocol::decode_packet(valid_span);
    REQUIRE(res.error == DecodeError::InvalidVersion);
  }

  SECTION("unsupported packet type (TC instead of TM)") {
    valid_span[0] |= std::byte{0x10};
    const auto res = orbipulse::protocol::decode_packet(valid_span);
    REQUIRE(res.error == DecodeError::UnsupportedPacketType);
  }

  SECTION("missing secondary header") {
    valid_span[0] &= ~std::byte{0x08};
    const auto res = orbipulse::protocol::decode_packet(valid_span);
    REQUIRE(res.error == DecodeError::MissingSecondaryHeader);
  }

  SECTION("length mismatch") {
    valid_span[5] = static_cast<std::byte>(std::to_integer<uint8_t>(valid_span[5]) + 1U);
    const auto res = orbipulse::protocol::decode_packet(valid_span);
    REQUIRE(res.error == DecodeError::LengthMismatch);
  }

  SECTION("CRC mismatch on payload bit flip") {
    valid_span[19] ^= std::byte{0x04};
    const auto res = orbipulse::protocol::decode_packet(valid_span);
    REQUIRE(res.error == DecodeError::CrcMismatch);
  }

  SECTION("invalid sample count with valid CRC") {
    valid_span[17] = std::byte{0};
    patch_crc(valid_span);
    const auto res = orbipulse::protocol::decode_packet(valid_span);
    REQUIRE(res.error == DecodeError::InvalidSampleCount);
  }

  SECTION("non-finite float (NaN) with valid CRC") {
    const uint32_t nan_bits = std::bit_cast<uint32_t>(std::numeric_limits<float>::quiet_NaN());
    valid_span[20] = static_cast<std::byte>((nan_bits >> 24U) & 0xFFU);
    valid_span[21] = static_cast<std::byte>((nan_bits >> 16U) & 0xFFU);
    valid_span[22] = static_cast<std::byte>((nan_bits >> 8U) & 0xFFU);
    valid_span[23] = static_cast<std::byte>(nan_bits & 0xFFU);
    patch_crc(valid_span);
    const auto res = orbipulse::protocol::decode_packet(valid_span);
    REQUIRE(res.error == DecodeError::NonFiniteFloat);
  }
}

TEST_CASE("CCSDS encoder rejects invalid sample counts and small buffers", "[ccsds]") {
  TelemetryPacket pkt = make_sample_packet();
  std::array<std::byte, 16> tiny{};
  REQUIRE(orbipulse::protocol::encode_packet(pkt, tiny) == 0U);

  pkt.sample_count = 0U;
  std::array<std::byte, orbipulse::protocol::kMaxFrameSize> full{};
  REQUIRE(orbipulse::protocol::encode_packet(pkt, full) == 0U);

  pkt.sample_count = static_cast<uint8_t>(orbipulse::protocol::kMaxSamplesPerPacket + 1U);
  REQUIRE(orbipulse::protocol::encode_packet(pkt, full) == 0U);
}
