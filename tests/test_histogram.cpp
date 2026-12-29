#include <cstdint>

#include <catch2/catch_test_macros.hpp>

#include "itchbook/histogram.hpp"

using itchbook::LatencyHistogram;

TEST_CASE("an empty histogram reports zeros", "[histogram]") {
  const LatencyHistogram h;
  CHECK(h.count() == 0);
  CHECK(h.min() == 0);
  CHECK(h.max() == 0);
  CHECK(h.mean() == 0.0);
  CHECK(h.percentile(99.0) == 0);
}

TEST_CASE("small values are recorded exactly", "[histogram]") {
  LatencyHistogram h;
  for (std::uint64_t v = 1; v <= 50; ++v) {
    h.record(v);
  }
  CHECK(h.count() == 50);
  CHECK(h.min() == 1);
  CHECK(h.max() == 50);
  CHECK(h.mean() == 25.5);
  CHECK(h.percentile(50.0) == 25);
  CHECK(h.percentile(90.0) == 45);
  CHECK(h.percentile(100.0) == 50);
  CHECK(h.percentile(0.0) == 1);
}

TEST_CASE("large values stay within the documented relative error", "[histogram]") {
  LatencyHistogram h;
  for (std::uint64_t v = 1; v <= 100'000; ++v) {
    h.record(v);
  }
  const auto within = [](std::uint64_t reported, std::uint64_t exact) {
    const double error = static_cast<double>(reported) - static_cast<double>(exact);
    return error >= 0.0 && error <= 0.04 * static_cast<double>(exact);
  };
  CHECK(within(h.percentile(50.0), 50'000));
  CHECK(within(h.percentile(99.0), 99'000));
  CHECK(within(h.percentile(99.9), 99'900));
  CHECK(h.percentile(100.0) == 100'000);
}

TEST_CASE("percentiles never exceed the observed maximum", "[histogram]") {
  LatencyHistogram h;
  h.record(1'000'001);
  CHECK(h.percentile(50.0) == 1'000'001);
  CHECK(h.percentile(99.9) == 1'000'001);
}

TEST_CASE("the full 64-bit range is accepted", "[histogram]") {
  LatencyHistogram h;
  h.record(0);
  h.record(~std::uint64_t{0});
  CHECK(h.count() == 2);
  CHECK(h.min() == 0);
  CHECK(h.max() == ~std::uint64_t{0});
}

TEST_CASE("merge combines counts and extremes", "[histogram]") {
  LatencyHistogram a;
  LatencyHistogram b;
  a.record(10);
  a.record(20);
  b.record(5);
  b.record(4'000);

  a.merge(b);
  CHECK(a.count() == 4);
  CHECK(a.min() == 5);
  CHECK(a.max() == 4'000);

  LatencyHistogram empty;
  a.merge(empty);
  CHECK(a.count() == 4);
  CHECK(a.min() == 5);
}
