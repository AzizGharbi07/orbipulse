#include "orbipulse/protocol/crc16.hpp"

#include <array>

namespace orbipulse::protocol {

namespace {

constexpr uint16_t kCrcPoly = 0x1021U;
constexpr uint16_t kCrcInit = 0xFFFFU;

constexpr std::array<uint16_t, 256> make_crc16_table() noexcept {
  std::array<uint16_t, 256> table{};
  for (uint16_t i = 0; i < 256; ++i) {
    uint16_t crc = static_cast<uint16_t>(i << 8U);
    for (int bit = 0; bit < 8; ++bit) {
      if ((crc & 0x8000U) != 0U) {
        crc = static_cast<uint16_t>(static_cast<uint16_t>(crc << 1U) ^ kCrcPoly);
      } else {
        crc = static_cast<uint16_t>(crc << 1U);
      }
    }
    table[i] = crc;
  }
  return table;
}

constexpr auto kCrc16Table = make_crc16_table();

}  // namespace

uint16_t crc16_ccitt_false(std::span<const std::byte> data) noexcept {
  uint16_t crc = kCrcInit;
  for (const std::byte b : data) {
    const auto idx =
        static_cast<std::size_t>(static_cast<uint8_t>((crc >> 8U) ^ std::to_integer<uint8_t>(b)));
    crc = static_cast<uint16_t>(static_cast<uint16_t>(crc << 8U) ^ kCrc16Table[idx]);
  }
  return crc;
}

}  // namespace orbipulse::protocol
