#include "itchbook/clock.hpp"

#include <thread>

namespace itchbook {

namespace {

double calibrate() noexcept {
#if ITCHBOOK_HAVE_TSC
  using steady = std::chrono::steady_clock;
  const auto wall_start = steady::now();
  const std::uint64_t tick_start = Clock::now();
  std::this_thread::sleep_for(std::chrono::milliseconds(25));
  const std::uint64_t tick_end = Clock::now();
  const auto wall_end = steady::now();

  const double elapsed_ns = static_cast<double>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(wall_end - wall_start).count());
  const double ticks = static_cast<double>(tick_end - tick_start);
  return ticks > 0.0 ? elapsed_ns / ticks : 1.0;
#else
  using period = std::chrono::steady_clock::period;
  return 1e9 * static_cast<double>(period::num) / static_cast<double>(period::den);
#endif
}

}  // namespace

double Clock::ns_per_tick() noexcept {
  static const double value = calibrate();
  return value;
}

}  // namespace itchbook
