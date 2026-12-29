// Bounded, wait-free single-producer single-consumer ring buffer.
//
// The producer and the consumer each own one index and keep a private cached
// copy of the other side's index, so in the steady state a push or pop touches
// only its own cache line and performs one relaxed load plus one release
// store. The two indices sit on separate cache lines to avoid false sharing.
//
// Thread safety: exactly one thread may call the push functions and exactly
// one (other) thread may call the pop functions.
#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <thread>
#include <type_traits>
#include <utility>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace itchbook {

/// Hint to the CPU that the caller is in a spin-wait loop.
inline void cpu_relax() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
  _mm_pause();
#else
  std::this_thread::yield();
#endif
}

#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(push)
#pragma warning(disable : 4324)  // padding from alignas is the whole point here
#endif

template <class T>
class SpscQueue {
  static_assert(std::is_nothrow_move_assignable_v<T>, "T must be nothrow move assignable");
  static_assert(std::is_default_constructible_v<T>, "T must be default constructible");

 public:
  /// Capacity is rounded up to a power of two so that wrapping is a mask.
  explicit SpscQueue(std::size_t min_capacity) {
    std::size_t capacity = 2;
    while (capacity < min_capacity) {
      capacity <<= 1;
    }
    mask_ = capacity - 1;
    buffer_ = std::make_unique<T[]>(capacity);
  }

  SpscQueue(const SpscQueue&) = delete;
  SpscQueue& operator=(const SpscQueue&) = delete;

  [[nodiscard]] std::size_t capacity() const noexcept { return mask_ + 1; }

  /// Producer side. Returns false if the queue is full.
  template <class U>
  bool try_push(U&& value) noexcept(std::is_nothrow_assignable_v<T&, U&&>) {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    if (tail - cached_head_ == capacity()) {
      cached_head_ = head_.load(std::memory_order_acquire);
      if (tail - cached_head_ == capacity()) {
        return false;
      }
    }
    buffer_[tail & mask_] = std::forward<U>(value);
    tail_.store(tail + 1, std::memory_order_release);
    return true;
  }

  /// Consumer side. Returns false if the queue is empty.
  bool try_pop(T& out) noexcept {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    if (head == cached_tail_) {
      cached_tail_ = tail_.load(std::memory_order_acquire);
      if (head == cached_tail_) {
        return false;
      }
    }
    out = std::move(buffer_[head & mask_]);
    head_.store(head + 1, std::memory_order_release);
    return true;
  }

  /// Consumer side. Invokes `fn` on up to `max_items` queued items and
  /// publishes the new head once for the whole batch. Returns the number of
  /// items consumed.
  template <class Fn>
  std::size_t consume(Fn&& fn, std::size_t max_items) {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    std::size_t available = cached_tail_ - head;
    if (available == 0) {
      cached_tail_ = tail_.load(std::memory_order_acquire);
      available = cached_tail_ - head;
      if (available == 0) {
        return 0;
      }
    }
    const std::size_t count = available < max_items ? available : max_items;
    for (std::size_t i = 0; i < count; ++i) {
      fn(buffer_[(head + i) & mask_]);
    }
    head_.store(head + count, std::memory_order_release);
    return count;
  }

  /// Approximate number of queued items. Exact only when both sides are idle.
  [[nodiscard]] std::size_t size_approx() const noexcept {
    return tail_.load(std::memory_order_acquire) - head_.load(std::memory_order_acquire);
  }

 private:
  // 64 bytes covers x86-64 and most AArch64 cores. A fixed constant is used in
  // place of std::hardware_destructive_interference_size, whose value is not
  // ABI-stable across compiler flags.
  static constexpr std::size_t kCacheLine = 64;

  alignas(kCacheLine) std::atomic<std::size_t> head_{0};
  std::size_t cached_tail_ = 0;  // consumer-owned

  alignas(kCacheLine) std::atomic<std::size_t> tail_{0};
  std::size_t cached_head_ = 0;  // producer-owned

  alignas(kCacheLine) std::size_t mask_ = 0;
  std::unique_ptr<T[]> buffer_;
};

#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(pop)
#endif

}  // namespace itchbook
