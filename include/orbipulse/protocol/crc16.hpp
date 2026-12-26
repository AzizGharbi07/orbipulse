#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace orbipulse::protocol {

/// Computes CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, xorout 0x0000, unreflected).
/// Standard check vector: "123456789" -> 0x29B1.
uint16_t crc16_ccitt_false(std::span<const std::byte> data) noexcept;

}  // namespace orbipulse::protocol
