// itchbench: self-contained benchmark. Generates a synthetic feed in memory and
// measures the order book, the SPSC queue and both replay pipelines.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

#include "cli.hpp"
#include "itchbook/book_builder.hpp"
#include "itchbook/clock.hpp"
#include "itchbook/generator.hpp"
#include "itchbook/order_book.hpp"
#include "itchbook/replay.hpp"
#include "itchbook/spsc_queue.hpp"

namespace {

using steady = std::chrono::steady_clock;

double seconds_since(steady::time_point start) {
  return std::chrono::duration<double>(steady::now() - start).count();
}

/// Times individual book operations on a book that stays around 20,000 live
/// orders spread over a few hundred price levels.
void bench_order_book(std::uint64_t operations) {
  itchbook::OrderBook book(1 << 16);
  itchbook::LatencyHistogram add_ns;
  itchbook::LatencyHistogram reduce_ns;
  itchbook::LatencyHistogram remove_ns;

  std::uint64_t state = 0x1234'5678'9ABC'DEF0ull;
  auto next = [&state] {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
  };

  std::vector<itchbook::OrderId> live;
  live.reserve(1 << 16);
  itchbook::OrderId next_id = 1;
  const itchbook::Price mid = 1'000'000;

  auto add_one = [&](bool timed) {
    const bool buy = (next() & 1) != 0;
    const auto offset = static_cast<itchbook::Price>(100 * (1 + next() % 150));
    const itchbook::Price price = buy ? mid - offset : mid + offset;
    const itchbook::OrderId id = next_id++;
    const std::uint64_t start = timed ? itchbook::Clock::now() : 0;
    book.add(id, buy ? itchbook::Side::Buy : itchbook::Side::Sell, price, 500);
    if (timed) {
      add_ns.record(itchbook::Clock::to_ns(itchbook::Clock::now() - start));
    }
    live.push_back(id);
  };

  for (int i = 0; i < 20'000; ++i) {
    add_one(false);
  }

  const auto start = steady::now();
  for (std::uint64_t i = 0; i < operations; ++i) {
    const std::uint64_t roll = next() % 100;
    if (roll < 45 || live.empty()) {
      add_one(true);
    } else {
      const std::size_t index = static_cast<std::size_t>(next() % live.size());
      const itchbook::OrderId id = live[index];
      if (roll < 60) {
        const std::uint64_t t0 = itchbook::Clock::now();
        book.reduce(id, 100);
        reduce_ns.record(itchbook::Clock::to_ns(itchbook::Clock::now() - t0));
        if (book.find(id) == nullptr) {
          live[index] = live.back();
          live.pop_back();
        }
      } else {
        const std::uint64_t t0 = itchbook::Clock::now();
        book.remove(id);
        remove_ns.record(itchbook::Clock::to_ns(itchbook::Clock::now() - t0));
        live[index] = live.back();
        live.pop_back();
      }
    }
  }
  const double elapsed = seconds_since(start);

  std::printf(
      "order book: %llu operations in %.3f s  ->  %.2f M ops/s (timing overhead included)\n",
      static_cast<unsigned long long>(operations), elapsed,
      static_cast<double>(operations) / elapsed / 1e6);
  cli::print_latency("add", add_ns);
  cli::print_latency("reduce", reduce_ns);
  cli::print_latency("remove", remove_ns);
}

void bench_spsc(std::uint64_t items) {
  itchbook::SpscQueue<std::uint64_t> queue(1 << 16);
  std::uint64_t sum = 0;

  const auto start = steady::now();
  std::thread consumer([&] {
    std::uint64_t received = 0;
    std::uint64_t value = 0;
    while (received < items) {
      if (queue.try_pop(value)) {
        sum += value;
        ++received;
      } else {
        itchbook::cpu_relax();
      }
    }
  });
  for (std::uint64_t i = 0; i < items; ++i) {
    while (!queue.try_push(i)) {
      itchbook::cpu_relax();
    }
  }
  consumer.join();
  const double elapsed = seconds_since(start);

  const std::uint64_t expected = items * (items - 1) / 2;
  std::printf("spsc queue: %llu items in %.3f s  ->  %.1f M items/s  (%s)\n",
              static_cast<unsigned long long>(items), elapsed,
              static_cast<double>(items) / elapsed / 1e6,
              sum == expected ? "checksum ok" : "CHECKSUM MISMATCH");
}

void bench_replay(const itchbook::GeneratedFeed& feed, bool threaded, int runs) {
  itchbook::ReplayResult best;
  bool digest_ok = true;
  for (int run = 0; run < runs; ++run) {
    itchbook::BookBuilder builder;
    itchbook::ReplayOptions options;
    options.threaded = threaded;
    itchbook::ReplayResult result = itchbook::replay(feed.data, builder, options);
    digest_ok = digest_ok && result.ok() && builder.digest() == feed.digest;
    if (run == 0 || result.seconds < best.seconds) {
      best = result;
    }
  }
  std::printf("replay (%s): %llu messages  ->  %.2f M msg/s, best of %d  (%s)\n",
              threaded ? "threaded" : "inline", static_cast<unsigned long long>(best.messages),
              best.messages_per_second() / 1e6, runs, digest_ok ? "digest ok" : "DIGEST MISMATCH");
  if (!threaded) {
    // Unthrottled threaded latency only measures how full the queue is.
    cli::print_latency("decode-to-book latency", best.latency_ns);
  }
}

/// Latency under a realistic load: the feed thread releases messages on a
/// fixed schedule instead of flooding the queue.
void bench_paced(const itchbook::GeneratedFeed& feed, double rate, std::size_t reserve) {
  itchbook::BookBuilder builder(reserve);
  itchbook::ReplayOptions options;
  options.threaded = true;
  options.messages_per_second = rate;
  options.latency_sample_every = 16;
  options.latency_warmup_messages = feed.messages / 10;
  const itchbook::ReplayResult result = itchbook::replay(feed.data, builder, options);
  const bool ok = result.ok() && builder.digest() == feed.digest;
  std::printf(
      "paced replay (threaded, %zu orders reserved per book): target %.2f M msg/s, achieved %.2f M "
      "msg/s  (%s)\n",
      reserve, rate / 1e6, result.messages_per_second() / 1e6,
      ok ? "digest ok" : "DIGEST MISMATCH");
  cli::print_latency("feed-to-book latency", result.latency_ns);
  std::puts("  (first 10% of messages excluded as warm-up)");
}

}  // namespace

int main(int argc, char** argv) {
  cli::Args args(argc, argv);
  if (args.flag("--help") || args.flag("-h")) {
    std::puts(
        "usage: itchbench [--messages N] [--symbols N] [--runs N]\n"
        "\n"
        "Benchmarks the order book, the SPSC queue and both replay pipelines on a\n"
        "synthetic feed generated in memory.\n"
        "  --messages N   feed size (default 5000000)\n"
        "  --symbols N    instruments in the feed (default 16)\n"
        "  --runs N       replay repetitions; the fastest is reported (default 5)\n"
        "  --rate N       message rate for the paced latency run (default 1000000)");
    return 0;
  }

  itchbook::GeneratorOptions options;
  options.messages = args.number("--messages", 5'000'000);
  options.symbols = static_cast<std::uint32_t>(args.number("--symbols", 16));
  const int runs = static_cast<int>(std::max<std::uint64_t>(1, args.number("--runs", 5)));

  std::printf("hardware threads: %u, clock resolution: %.3f ns/tick\n\n",
              std::thread::hardware_concurrency(), itchbook::Clock::ns_per_tick());

  bench_order_book(options.messages);
  std::puts("");
  bench_spsc(options.messages * 4);
  std::puts("");

  const itchbook::GeneratedFeed feed = itchbook::generate_feed(options);
  std::printf("synthetic feed: %llu messages, %.1f MB, %zu symbols\n",
              static_cast<unsigned long long>(feed.messages),
              static_cast<double>(feed.data.size()) / 1e6, feed.symbols.size());
  bench_replay(feed, false, runs);
  bench_replay(feed, true, runs);
  std::puts("");
  const auto rate = static_cast<double>(args.number("--rate", 1'000'000));
  bench_paced(feed, rate, 1024);
  bench_paced(feed, rate, std::size_t{1} << 17);
  return 0;
}
