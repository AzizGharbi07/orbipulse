#pragma once

#include <cstdint>
#include <unordered_map>

namespace orbipulse::protocol {

inline constexpr uint16_t kSequenceModulus = 16384U;
inline constexpr uint16_t kSequenceHalfWindow = 8192U;
inline constexpr uint16_t kSlidingWindowBits = 64U;

enum class SequenceStatus : uint8_t {
  First,
  InOrder,
  Gap,
  Duplicate,
  OutOfOrder,
  Stale,
};

struct SequenceOutcome {
  SequenceStatus status{SequenceStatus::First};
  uint16_t gap_count{0};
};

/// Tracks 14-bit CCSDS sequence counters per (spacecraft_id, apid) stream using modular
/// arithmetic and a 64-bit sliding bitmap for duplicate and out-of-order detection.
class SequenceTracker {
 public:
  SequenceOutcome observe(uint16_t spacecraft_id, uint16_t apid, uint16_t seq_count);
  void reset() noexcept { streams_.clear(); }
  [[nodiscard]] std::size_t stream_count() const noexcept { return streams_.size(); }

 private:
  struct StreamState {
    uint16_t last_seq{0};
    uint64_t seen_mask{0};
  };

  static constexpr uint32_t make_key(uint16_t spacecraft_id, uint16_t apid) noexcept {
    return (static_cast<uint32_t>(spacecraft_id) << 16U) | static_cast<uint32_t>(apid);
  }

  std::unordered_map<uint32_t, StreamState> streams_;
};

}  // namespace orbipulse::protocol
