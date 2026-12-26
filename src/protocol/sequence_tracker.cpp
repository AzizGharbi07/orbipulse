#include "orbipulse/protocol/sequence_tracker.hpp"

namespace orbipulse::protocol {

SequenceOutcome SequenceTracker::observe(uint16_t spacecraft_id, uint16_t apid, uint16_t seq_count) {
  const auto seq = static_cast<uint16_t>(seq_count & (kSequenceModulus - 1U));
  const uint32_t key = make_key(spacecraft_id, apid);

  auto it = streams_.find(key);
  if (it == streams_.end()) {
    streams_.emplace(key, StreamState{.last_seq = seq, .seen_mask = 1ULL});
    return SequenceOutcome{.status = SequenceStatus::First, .gap_count = 0};
  }

  StreamState& state = it->second;
  const auto forward_delta = static_cast<uint16_t>(
      (static_cast<uint32_t>(seq) + kSequenceModulus - static_cast<uint32_t>(state.last_seq)) &
      (kSequenceModulus - 1U));

  if (forward_delta == 0U) {
    return SequenceOutcome{.status = SequenceStatus::Duplicate, .gap_count = 0};
  }

  if (forward_delta < kSequenceHalfWindow) {
    // Packet is strictly newer than last_seq (including wraparound across 16383 -> 0).
    if (forward_delta >= kSlidingWindowBits) {
      state.seen_mask = 1ULL;
    } else {
      state.seen_mask = (state.seen_mask << forward_delta) | 1ULL;
    }
    state.last_seq = seq;
    if (forward_delta == 1U) {
      return SequenceOutcome{.status = SequenceStatus::InOrder, .gap_count = 0};
    }
    return SequenceOutcome{.status = SequenceStatus::Gap,
                           .gap_count = static_cast<uint16_t>(forward_delta - 1U)};
  }

  // Packet is behind last_seq in 14-bit modular space.
  const auto backward_delta = static_cast<uint16_t>(
      (static_cast<uint32_t>(state.last_seq) + kSequenceModulus - static_cast<uint32_t>(seq)) &
      (kSequenceModulus - 1U));
  if (backward_delta >= kSlidingWindowBits) {
    return SequenceOutcome{.status = SequenceStatus::Stale, .gap_count = 0};
  }

  const uint64_t bit = uint64_t{1} << backward_delta;
  if ((state.seen_mask & bit) != 0ULL) {
    return SequenceOutcome{.status = SequenceStatus::Duplicate, .gap_count = 0};
  }

  state.seen_mask |= bit;
  return SequenceOutcome{.status = SequenceStatus::OutOfOrder, .gap_count = 0};
}

}  // namespace orbipulse::protocol
