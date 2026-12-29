// Replays an ITCH capture through the decoder and the book builder.
//
// Two pipelines are provided:
//   * inline   - decode and apply on the calling thread;
//   * threaded - a feed thread decodes into a lock-free SPSC queue and a book
//                thread applies, the usual split in a live feed handler.
// Both produce identical books for the same input.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>

#include "itchbook/book_builder.hpp"
#include "itchbook/histogram.hpp"
#include "itchbook/itch.hpp"
#include "itchbook/mapped_file.hpp"

namespace itchbook {

struct ReplayOptions {
  bool threaded = false;
  std::size_t queue_capacity = std::size_t{1} << 16;
  /// Measure latency on every Nth message. 0 disables measurement.
  std::uint32_t latency_sample_every = 64;
  /// Messages at the start of the capture to leave out of the latency
  /// statistics, so one-off start-up costs (book allocation, cold caches) do
  /// not dominate the tail.
  std::uint64_t latency_warmup_messages = 0;
  /// Target replay rate in messages per second. 0 replays as fast as possible.
  ///
  /// Latency is only meaningful when paced: an unthrottled replay keeps the
  /// queue full, so it measures queue depth, not the pipeline. When paced,
  /// latency is measured from each message's scheduled send time, so a feed
  /// thread that falls behind schedule shows up in the tail instead of being
  /// hidden (no coordinated omission).
  double messages_per_second = 0.0;
};

struct ReplayResult {
  std::uint64_t messages = 0;
  std::uint64_t bytes = 0;
  double seconds = 0.0;
  /// Nanoseconds from the start of decoding a message (or, when paced, from
  /// its scheduled send time) to its book update being complete. In threaded
  /// mode this includes the queue transit.
  LatencyHistogram latency_ns;
  itch::ParseStatus status = itch::ParseStatus::Ok;
  bool truncated = false;

  [[nodiscard]] bool ok() const noexcept { return status == itch::ParseStatus::Ok && !truncated; }
  [[nodiscard]] double messages_per_second() const noexcept {
    return seconds > 0.0 ? static_cast<double>(messages) / seconds : 0.0;
  }
};

/// Replays a framed ITCH buffer into `builder` as fast as possible.
ReplayResult replay(std::span<const std::uint8_t> data, BookBuilder& builder,
                    const ReplayOptions& options = {});

/// Memory-maps `path` and replays it. Throws std::system_error if the file
/// cannot be opened.
ReplayResult replay_file(const std::filesystem::path& path, BookBuilder& builder,
                         const ReplayOptions& options = {});

/// Steps through a capture a bounded number of messages at a time, so a caller
/// can inspect the books between steps. This is what the Python bindings use.
class Replayer {
 public:
  explicit Replayer(const std::filesystem::path& path);
  explicit Replayer(std::span<const std::uint8_t> data);

  /// Decodes and applies up to `max_messages`. Returns how many were applied;
  /// 0 means the capture is exhausted or a malformed message was reached.
  std::uint64_t advance(std::uint64_t max_messages);

  /// Advances until the exchange timestamp reaches `timestamp_ns` (nanoseconds
  /// since midnight) or the capture ends. Returns how many messages were applied.
  std::uint64_t advance_until(std::uint64_t timestamp_ns);

  [[nodiscard]] BookBuilder& builder() noexcept { return builder_; }
  [[nodiscard]] const BookBuilder& builder() const noexcept { return builder_; }
  [[nodiscard]] std::uint64_t messages() const noexcept { return messages_; }
  [[nodiscard]] bool done() const noexcept { return done_; }
  [[nodiscard]] itch::ParseStatus status() const noexcept { return status_; }
  [[nodiscard]] bool truncated() const noexcept { return cursor_.truncated(); }

 private:
  bool step();

  MappedFile file_;
  itch::FrameCursor cursor_;
  BookBuilder builder_;
  std::uint64_t messages_ = 0;
  itch::ParseStatus status_ = itch::ParseStatus::Ok;
  bool done_ = false;
};

}  // namespace itchbook
