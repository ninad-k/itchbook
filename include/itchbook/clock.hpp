// Low-overhead monotonic clock for latency measurement.
//
// On x86-64 this reads the time-stamp counter directly, which costs a handful
// of nanoseconds and resolves well below the 100 ns granularity that some
// standard-library steady clocks have. It assumes an invariant TSC, which
// every x86-64 processor of the last decade provides. Elsewhere it falls back
// to std::chrono::steady_clock.
#pragma once

#include <chrono>
#include <cstdint>

#if defined(__x86_64__) || defined(_M_X64)
#define ITCHBOOK_HAVE_TSC 1
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
#else
#define ITCHBOOK_HAVE_TSC 0
#endif

namespace itchbook {

struct Clock {
  /// Current time in clock ticks. Never returns 0.
  static std::uint64_t now() noexcept {
#if ITCHBOOK_HAVE_TSC
    return __rdtsc();
#else
    return static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
  }

  /// Nanoseconds per tick. Calibrated once, on first use.
  static double ns_per_tick() noexcept;

  /// Converts a tick difference to nanoseconds.
  static std::uint64_t to_ns(std::uint64_t ticks) noexcept {
    return static_cast<std::uint64_t>(static_cast<double>(ticks) * ns_per_tick());
  }
};

}  // namespace itchbook
