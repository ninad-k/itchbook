// Fixed-memory latency histogram with bounded relative error.
//
// Values below 64 get one bucket each. Above that, every power-of-two range is
// split into 32 equal buckets, so a reported percentile is within about 3% of
// the true value at any magnitude. Recording is a couple of shifts and an
// increment, with no allocation, which makes it safe to call on a hot path.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace itchbook {

class LatencyHistogram {
 public:
  void record(std::uint64_t value) noexcept {
    ++buckets_[bucket_of(value)];
    ++count_;
    sum_ += value;
    if (value < min_) {
      min_ = value;
    }
    if (value > max_) {
      max_ = value;
    }
  }

  [[nodiscard]] std::uint64_t count() const noexcept { return count_; }
  [[nodiscard]] std::uint64_t min() const noexcept { return count_ == 0 ? 0 : min_; }
  [[nodiscard]] std::uint64_t max() const noexcept { return max_; }
  [[nodiscard]] double mean() const noexcept {
    return count_ == 0 ? 0.0 : static_cast<double>(sum_) / static_cast<double>(count_);
  }

  /// Value at or below which `percent` of samples fall, e.g. 99.9. Reports the
  /// upper edge of the bucket holding that rank, clamped to the observed max.
  [[nodiscard]] std::uint64_t percentile(double percent) const noexcept {
    if (count_ == 0) {
      return 0;
    }
    if (percent <= 0.0) {
      return min();
    }
    if (percent >= 100.0) {
      return max_;
    }
    const double exact = percent / 100.0 * static_cast<double>(count_);
    auto rank = static_cast<std::uint64_t>(exact);
    if (static_cast<double>(rank) < exact) {
      ++rank;  // ceiling
    }
    if (rank == 0) {
      rank = 1;
    }
    std::uint64_t seen = 0;
    for (std::size_t i = 0; i < kBuckets; ++i) {
      seen += buckets_[i];
      if (seen >= rank) {
        const std::uint64_t edge = upper_edge(i);
        return edge < max_ ? edge : max_;
      }
    }
    return max_;
  }

  void merge(const LatencyHistogram& other) noexcept {
    for (std::size_t i = 0; i < kBuckets; ++i) {
      buckets_[i] += other.buckets_[i];
    }
    count_ += other.count_;
    sum_ += other.sum_;
    if (other.count_ != 0) {
      if (other.min_ < min_) {
        min_ = other.min_;
      }
      if (other.max_ > max_) {
        max_ = other.max_;
      }
    }
  }

 private:
  static constexpr unsigned kLinearBits = 6;  // values < 64 are exact
  static constexpr unsigned kSubBits = 5;     // 32 buckets per octave
  static constexpr std::size_t kLinear = std::size_t{1} << kLinearBits;
  static constexpr std::size_t kSub = std::size_t{1} << kSubBits;
  static constexpr std::size_t kBuckets = kLinear + (64 - kLinearBits) * kSub;

  static constexpr std::size_t bucket_of(std::uint64_t value) noexcept {
    if (value < kLinear) {
      return static_cast<std::size_t>(value);
    }
    const unsigned exponent = static_cast<unsigned>(std::bit_width(value)) - 1u;
    const std::size_t sub = static_cast<std::size_t>(value >> (exponent - kSubBits)) & (kSub - 1);
    return kLinear + (exponent - kLinearBits) * kSub + sub;
  }

  static constexpr std::uint64_t upper_edge(std::size_t bucket) noexcept {
    if (bucket < kLinear) {
      return bucket;
    }
    const std::size_t offset = bucket - kLinear;
    const unsigned exponent = static_cast<unsigned>(offset / kSub) + kLinearBits;
    const std::uint64_t sub = offset % kSub;
    const std::uint64_t width = std::uint64_t{1} << (exponent - kSubBits);
    const std::uint64_t lower = (std::uint64_t{1} << exponent) + sub * width;
    return lower + (width - 1);
  }

  std::array<std::uint64_t, kBuckets> buckets_{};
  std::uint64_t count_ = 0;
  std::uint64_t sum_ = 0;
  std::uint64_t min_ = ~std::uint64_t{0};
  std::uint64_t max_ = 0;
};

}  // namespace itchbook
