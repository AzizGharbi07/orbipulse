#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <string_view>
#include <vector>

#include "orbipulse/protocol/crc16.hpp"

namespace {

std::vector<std::byte> to_bytes(std::string_view text) {
  std::vector<std::byte> out;
  out.reserve(text.size());
  for (const char ch : text) {
    out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
  }
  return out;
}

}  // namespace

TEST_CASE("CRC-16/CCITT-FALSE matches standard check vector", "[crc16]") {
  const auto data = to_bytes("123456789");
  REQUIRE(orbipulse::protocol::crc16_ccitt_false(data) == 0x29B1U);
}

TEST_CASE("CRC-16/CCITT-FALSE handles empty input and single-bit flip", "[crc16]") {
  REQUIRE(orbipulse::protocol::crc16_ccitt_false({}) == 0xFFFFU);

  auto data = to_bytes("ESOC-TM-FRAME");
  const uint16_t orig = orbipulse::protocol::crc16_ccitt_false(data);
  data[4] ^= std::byte{0x01};
  const uint16_t flipped = orbipulse::protocol::crc16_ccitt_false(data);
  REQUIRE(orig != flipped);
}
