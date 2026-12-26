#include <catch2/catch_test_macros.hpp>

#include "orbipulse/protocol/sequence_tracker.hpp"

using orbipulse::protocol::SequenceStatus;
using orbipulse::protocol::SequenceTracker;

TEST_CASE("SequenceTracker detects first, in-order, gaps, duplicates, and out-of-order",
          "[sequence]") {
  SequenceTracker tracker;
  constexpr uint16_t sc = 0x0E5AU;
  constexpr uint16_t apid = 0x101U;

  REQUIRE(tracker.observe(sc, apid, 10).status == SequenceStatus::First);
  REQUIRE(tracker.observe(sc, apid, 11).status == SequenceStatus::InOrder);

  // Skip 12 and 13 -> gap of 2
  const auto gap = tracker.observe(sc, apid, 14);
  REQUIRE(gap.status == SequenceStatus::Gap);
  REQUIRE(gap.gap_count == 2U);

  // Late arrival of 12 -> OutOfOrder, repeat -> Duplicate
  REQUIRE(tracker.observe(sc, apid, 12).status == SequenceStatus::OutOfOrder);
  REQUIRE(tracker.observe(sc, apid, 12).status == SequenceStatus::Duplicate);
  REQUIRE(tracker.observe(sc, apid, 14).status == SequenceStatus::Duplicate);

  // Next in order
  REQUIRE(tracker.observe(sc, apid, 15).status == SequenceStatus::InOrder);
}

TEST_CASE("SequenceTracker handles 14-bit wraparound across 16383 -> 0", "[sequence]") {
  SequenceTracker tracker;
  constexpr uint16_t sc = 0x0E5BU;
  constexpr uint16_t apid = 0x102U;

  REQUIRE(tracker.observe(sc, apid, 16382).status == SequenceStatus::First);
  REQUIRE(tracker.observe(sc, apid, 16383).status == SequenceStatus::InOrder);
  REQUIRE(tracker.observe(sc, apid, 0).status == SequenceStatus::InOrder);
  REQUIRE(tracker.observe(sc, apid, 1).status == SequenceStatus::InOrder);
  // Duplicate across wraparound
  REQUIRE(tracker.observe(sc, apid, 16383).status == SequenceStatus::Duplicate);
}

TEST_CASE("SequenceTracker marks packets older than 64-bit window as stale and isolates streams",
          "[sequence]") {
  SequenceTracker tracker;
  REQUIRE(tracker.observe(0x0E5AU, 0x101U, 100).status == SequenceStatus::First);
  REQUIRE(tracker.observe(0x0E5AU, 0x101U, 200).status == SequenceStatus::Gap);
  REQUIRE(tracker.observe(0x0E5AU, 0x101U, 120).status == SequenceStatus::Stale);

  // Different spacecraft / APID stream is tracked independently
  REQUIRE(tracker.observe(0x0E5BU, 0x101U, 100).status == SequenceStatus::First);
  REQUIRE(tracker.stream_count() == 2U);
}
