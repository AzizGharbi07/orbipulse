#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <span>
#include <type_traits>
#include <utility>

namespace orbipulse::lockfree {

inline constexpr std::size_t kCacheLineSize = 64;

/// Lock-free, bounded single-producer single-consumer (SPSC) ring buffer.
/// Producer and consumer indices live on distinct cache lines to eliminate false sharing.
/// Uses cached peer indices so atomic loads only happen when the local view appears full/empty.
template <typename T, std::size_t Capacity>
class SpscRingBuffer {
  static_assert(Capacity >= 2, "Capacity must be at least 2");
  static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of 2");
  static_assert(std::is_move_assignable_v<T>, "T must be move-assignable");

 public:
  SpscRingBuffer() = default;
  SpscRingBuffer(const SpscRingBuffer&) = delete;
  SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;
  SpscRingBuffer(SpscRingBuffer&&) = delete;
  SpscRingBuffer& operator=(SpscRingBuffer&&) = delete;
  ~SpscRingBuffer() = default;

  bool try_push(const T& item) noexcept(std::is_nothrow_copy_assignable_v<T>) {
    const std::size_t tail = producer_.tail.load(std::memory_order_relaxed);
    const std::size_t next_tail = (tail + 1U) & kMask;
    if (next_tail == producer_.cached_head) {
      producer_.cached_head = consumer_.head.load(std::memory_order_acquire);
      if (next_tail == producer_.cached_head) {
        return false;
      }
    }
    buffer_[tail] = item;
    producer_.tail.store(next_tail, std::memory_order_release);
    return true;
  }

  bool try_push(T&& item) noexcept(std::is_nothrow_move_assignable_v<T>) {
    const std::size_t tail = producer_.tail.load(std::memory_order_relaxed);
    const std::size_t next_tail = (tail + 1U) & kMask;
    if (next_tail == producer_.cached_head) {
      producer_.cached_head = consumer_.head.load(std::memory_order_acquire);
      if (next_tail == producer_.cached_head) {
        return false;
      }
    }
    buffer_[tail] = std::move(item);
    producer_.tail.store(next_tail, std::memory_order_release);
    return true;
  }

  bool try_pop(T& out_item) noexcept(std::is_nothrow_move_assignable_v<T>) {
    const std::size_t head = consumer_.head.load(std::memory_order_relaxed);
    if (head == consumer_.cached_tail) {
      consumer_.cached_tail = producer_.tail.load(std::memory_order_acquire);
      if (head == consumer_.cached_tail) {
        return false;
      }
    }
    out_item = std::move(buffer_[head]);
    consumer_.head.store((head + 1U) & kMask, std::memory_order_release);
    return true;
  }

  std::size_t try_pop_batch(std::span<T> out_items) noexcept(std::is_nothrow_move_assignable_v<T>) {
    if (out_items.empty()) {
      return 0;
    }
    std::size_t head = consumer_.head.load(std::memory_order_relaxed);
    if (head == consumer_.cached_tail) {
      consumer_.cached_tail = producer_.tail.load(std::memory_order_acquire);
      if (head == consumer_.cached_tail) {
        return 0;
      }
    }

    std::size_t popped = 0;
    const std::size_t max_count = out_items.size();
    while (popped < max_count && head != consumer_.cached_tail) {
      out_items[popped] = std::move(buffer_[head]);
      head = (head + 1U) & kMask;
      ++popped;
    }
    consumer_.head.store(head, std::memory_order_release);
    return popped;
  }

  [[nodiscard]] std::size_t size_approx() const noexcept {
    const std::size_t tail = producer_.tail.load(std::memory_order_acquire);
    const std::size_t head = consumer_.head.load(std::memory_order_acquire);
    return (tail - head) & kMask;
  }

  [[nodiscard]] bool empty_approx() const noexcept { return size_approx() == 0U; }

  /// Usable capacity is Capacity - 1 because one slot distinguishes full from empty.
  static constexpr std::size_t capacity() noexcept { return Capacity - 1U; }

 private:
  static constexpr std::size_t kMask = Capacity - 1U;

  struct alignas(kCacheLineSize) ProducerState {
    std::atomic<std::size_t> tail{0};
    std::size_t cached_head{0};
  };

  struct alignas(kCacheLineSize) ConsumerState {
    std::atomic<std::size_t> head{0};
    std::size_t cached_tail{0};
  };

  ProducerState producer_{};
  ConsumerState consumer_{};
  std::array<T, Capacity> buffer_{};
};

}  // namespace orbipulse::lockfree
