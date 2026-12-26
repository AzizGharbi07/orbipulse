#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

#include "orbipulse/lockfree/spsc_ring_buffer.hpp"

using orbipulse::lockfree::SpscRingBuffer;

TEST_CASE("SpscRingBuffer enforces FIFO ordering, capacity, and batch pop", "[lockfree]") {
  SpscRingBuffer<int, 8> ring;
  REQUIRE(ring.capacity() == 7U);
  REQUIRE(ring.empty_approx());

  for (int i = 1; i <= 7; ++i) {
    REQUIRE(ring.try_push(i));
  }
  REQUIRE_FALSE(ring.try_push(8));
  REQUIRE(ring.size_approx() == 7U);

  int out = 0;
  REQUIRE(ring.try_pop(out));
  REQUIRE(out == 1);

  std::array<int, 4> batch{};
  REQUIRE(ring.try_pop_batch(batch) == 4U);
  REQUIRE(batch == std::array<int, 4>{2, 3, 4, 5});

  std::array<int, 4> tail_batch{};
  REQUIRE(ring.try_pop_batch(tail_batch) == 2U);
  REQUIRE(tail_batch[0] == 6);
  REQUIRE(tail_batch[1] == 7);
  REQUIRE(ring.empty_approx());
  REQUIRE_FALSE(ring.try_pop(out));
}

TEST_CASE("SpscRingBuffer transfers 250k items lock-free across threads without loss",
          "[lockfree][stress]") {
  constexpr uint64_t kTotalItems = 250000ULL;
  SpscRingBuffer<uint64_t, 1024> ring;

  std::thread producer([&]() {
    for (uint64_t i = 0; i < kTotalItems; ++i) {
      while (!ring.try_push(i)) {
        std::this_thread::yield();
      }
    }
  });

  uint64_t expected = 0;
  std::atomic<bool> order_error{false};
  std::thread consumer([&]() {
    uint64_t value = 0;
    while (expected < kTotalItems) {
      if (ring.try_pop(value)) {
        if (value != expected) {
          order_error.store(true, std::memory_order_relaxed);
          return;
        }
        ++expected;
      } else {
        std::this_thread::yield();
      }
    }
  });

  producer.join();
  consumer.join();

  REQUIRE_FALSE(order_error.load());
  REQUIRE(expected == kTotalItems);
  REQUIRE(ring.empty_approx());
}
