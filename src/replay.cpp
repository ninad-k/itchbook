#include "itchbook/replay.hpp"

#include <atomic>
#include <chrono>
#include <thread>

#include "itchbook/book_event.hpp"
#include "itchbook/clock.hpp"
#include "itchbook/spsc_queue.hpp"

namespace itchbook {

namespace {

/// Counts down to the next message whose latency is sampled. Sampling keeps
/// the cost of reading the clock off most messages.
class Sampler {
 public:
  explicit Sampler(const ReplayOptions& options) noexcept
      : every_(options.latency_sample_every),
        countdown_(options.latency_sample_every),
        warmup_(options.latency_warmup_messages) {}

  bool operator()() noexcept {
    if (every_ == 0) {
      return false;
    }
    if (warmup_ != 0) {
      --warmup_;
      return false;
    }
    if (--countdown_ != 0) {
      return false;
    }
    countdown_ = every_;
    return true;
  }

 private:
  std::uint32_t every_;
  std::uint32_t countdown_;
  std::uint64_t warmup_;
};

/// Releases messages on a fixed schedule by spinning on the clock. Spinning,
/// not sleeping: OS timers are far too coarse for sub-microsecond intervals.
class Pacer {
 public:
  explicit Pacer(double messages_per_second) noexcept {
    if (messages_per_second > 0.0) {
      interval_ticks_ = 1e9 / messages_per_second / Clock::ns_per_tick();
      next_ = static_cast<double>(Clock::now());
    }
  }

  [[nodiscard]] bool enabled() const noexcept { return interval_ticks_ > 0.0; }

  /// Blocks until the next message is due and returns its scheduled time in
  /// clock ticks. Must only be called when enabled.
  std::uint64_t wait() noexcept {
    next_ += interval_ticks_;
    const auto due = static_cast<std::uint64_t>(next_);
    while (Clock::now() < due) {
      cpu_relax();
    }
    return due;
  }

 private:
  double interval_ticks_ = 0.0;
  double next_ = 0.0;
};

ReplayResult replay_inline(std::span<const std::uint8_t> data, BookBuilder& builder,
                           const ReplayOptions& options) {
  ReplayResult result;
  auto sink = [&builder](const BookEvent& event) { builder.apply(event); };
  itch::EventDecoder decoder(sink);
  itch::FrameCursor cursor(data);
  Sampler sample(options);
  Pacer pacer(options.messages_per_second);

  std::span<const std::uint8_t> message;
  while (cursor.next(message)) {
    const std::uint64_t due = pacer.enabled() ? pacer.wait() : 0;
    const bool sampled = sample();
    const std::uint64_t start = !sampled ? 0 : pacer.enabled() ? due : Clock::now();
    const itch::ParseStatus status = itch::parse_message(message, decoder);
    if (status != itch::ParseStatus::Ok) {
      result.status = status;
      return result;
    }
    if (sampled) {
      const std::uint64_t now = Clock::now();
      result.latency_ns.record(now > start ? Clock::to_ns(now - start) : 0);
    }
    ++result.messages;
    result.bytes = cursor.offset();
  }
  result.truncated = cursor.truncated();
  return result;
}

ReplayResult replay_threaded(std::span<const std::uint8_t> data, BookBuilder& builder,
                             const ReplayOptions& options) {
  ReplayResult result;
  SpscQueue<BookEvent> queue(options.queue_capacity);
  std::atomic<bool> feed_done{false};
  LatencyHistogram latency;

  // Book thread: owns the builder and the histogram until it is joined.
  std::thread book_thread([&] {
    auto apply = [&](const BookEvent& event) {
      builder.apply(event);
      if (event.recv_ticks != 0) {
        const std::uint64_t now = Clock::now();
        latency.record(now > event.recv_ticks ? Clock::to_ns(now - event.recv_ticks) : 0);
      }
    };
    constexpr std::size_t kBatch = 256;
    for (;;) {
      if (queue.consume(apply, kBatch) != 0) {
        continue;
      }
      if (feed_done.load(std::memory_order_acquire)) {
        // The feed thread published everything before setting the flag, so
        // one more drain is guaranteed to see the rest.
        while (queue.consume(apply, kBatch) != 0) {
        }
        return;
      }
      cpu_relax();
    }
  });

  // Feed thread: this one. Decodes and publishes.
  auto sink = [&queue](const BookEvent& event) {
    while (!queue.try_push(event)) {
      cpu_relax();
    }
  };
  itch::EventDecoder decoder(sink);
  itch::FrameCursor cursor(data);
  Sampler sample(options);
  Pacer pacer(options.messages_per_second);

  std::span<const std::uint8_t> message;
  while (cursor.next(message)) {
    const std::uint64_t due = pacer.enabled() ? pacer.wait() : 0;
    decoder.recv_ticks = !sample() ? 0 : pacer.enabled() ? due : Clock::now();
    const itch::ParseStatus status = itch::parse_message(message, decoder);
    if (status != itch::ParseStatus::Ok) {
      result.status = status;
      break;
    }
    ++result.messages;
    result.bytes = cursor.offset();
  }
  result.truncated = cursor.truncated();

  feed_done.store(true, std::memory_order_release);
  book_thread.join();
  result.latency_ns = latency;
  return result;
}

}  // namespace

ReplayResult replay(std::span<const std::uint8_t> data, BookBuilder& builder,
                    const ReplayOptions& options) {
  (void)Clock::ns_per_tick();  // calibrate before the timed region
  const auto start = std::chrono::steady_clock::now();
  ReplayResult result = options.threaded ? replay_threaded(data, builder, options)
                                         : replay_inline(data, builder, options);
  const auto end = std::chrono::steady_clock::now();
  result.seconds = std::chrono::duration<double>(end - start).count();
  return result;
}

ReplayResult replay_file(const std::filesystem::path& path, BookBuilder& builder,
                         const ReplayOptions& options) {
  const MappedFile file(path);
  return replay(file.bytes(), builder, options);
}

Replayer::Replayer(const std::filesystem::path& path) : file_(path), cursor_(file_.bytes()) {}

Replayer::Replayer(std::span<const std::uint8_t> data) : cursor_(data) {}

bool Replayer::step() {
  std::span<const std::uint8_t> message;
  if (!cursor_.next(message)) {
    done_ = true;
    return false;
  }
  auto sink = [this](const BookEvent& event) { builder_.apply(event); };
  itch::EventDecoder decoder(sink);
  status_ = itch::parse_message(message, decoder);
  if (status_ != itch::ParseStatus::Ok) {
    done_ = true;
    return false;
  }
  ++messages_;
  return true;
}

std::uint64_t Replayer::advance(std::uint64_t max_messages) {
  std::uint64_t applied = 0;
  while (!done_ && applied < max_messages && step()) {
    ++applied;
  }
  return applied;
}

std::uint64_t Replayer::advance_until(std::uint64_t timestamp_ns) {
  std::uint64_t applied = 0;
  while (!done_ && builder_.last_exchange_ts_ns() < timestamp_ns && step()) {
    ++applied;
  }
  return applied;
}

}  // namespace itchbook
