# itchbook

[![CI](https://github.com/ninad-k/itchbook/actions/workflows/ci.yml/badge.svg)](https://github.com/ninad-k/itchbook/actions/workflows/ci.yml)
[![License: Apache 2.0](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)

A limit order book and market-data replay engine in C++20. It decodes NASDAQ
TotalView-ITCH 5.0, rebuilds the full order-by-order book for every instrument,
and replays a capture through either a single thread or a feed-thread /
book-thread pipeline joined by a lock-free queue. A price-time priority matching
engine and Python bindings make it usable as the core of a backtester.

```mermaid
flowchart LR
    F[("ITCH 5.0 capture<br/>memory-mapped")] --> D["Decoder<br/>zero-copy, big-endian"]
    D -- BookEvent --> Q{{"SPSC ring buffer<br/>lock-free"}}
    Q --> B["Book builder<br/>one book per symbol"]
    B --> O[("Order books")]
    O --> P["Python bindings"]
    O --> T["Top of book, depth,<br/>trade prints"]
    M["Matching engine"] --- O
```

## What is in it

| Component | Header | Notes |
|---|---|---|
| ITCH 5.0 decoder | [`itch.hpp`](include/itchbook/itch.hpp) | Zero-copy, static dispatch to a handler, validates every length. Recognises all 23 message types and decodes the ten needed to build books. |
| Order book | [`order_book.hpp`](include/itchbook/order_book.hpp) | Contiguous order pool, intrusive FIFO per price level, sorted level arrays with the best price at the back, open-addressing id index. No allocation per order in the steady state. |
| Matching engine | [`matching_engine.hpp`](include/itchbook/matching_engine.hpp) | Limit and market orders, cancel, modify, price-time priority, fill callbacks. |
| SPSC queue | [`spsc_queue.hpp`](include/itchbook/spsc_queue.hpp) | Bounded, wait-free, cache-line-separated indices with cached counterparts, batch consume. |
| Replay | [`replay.hpp`](include/itchbook/replay.hpp) | Inline or threaded, unthrottled or paced, sampled latency histogram, stepwise `Replayer`. |
| Latency histogram | [`histogram.hpp`](include/itchbook/histogram.hpp) | Log-linear buckets, about 3% relative error, allocation-free recording. |
| Feed generator | [`generator.hpp`](include/itchbook/generator.hpp) | Deterministic, valid ITCH 5.0 from a seed, with the expected book digest. |
| Python bindings | [`python/`](python/bindings.cpp) | pybind11: step a replay, read the book, receive trades, run the matching engine. |

## Quick start

Requirements: CMake 3.22 or newer, Ninja, and a C++20 compiler. CI builds with
GCC 14 and Clang 18 on Linux, MSVC 2022 on Windows and Apple Clang on macOS.
Catch2 and pybind11 are fetched by CMake.

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
```

Generate a capture, replay it, and print a book:

```sh
./build/release/tools/itchgen --messages 2000000 --symbols 8 -o sample.itch
./build/release/tools/itchreplay sample.itch --symbol SYM003
```

```text
inline pipeline: 2000011 messages, 63.2 MB in 0.138 s  ->  14.45 M msg/s
  decode-to-book latency p50     41 ns   p99    471 ns   p99.9   2815 ns   max   164847 ns   (31250 samples)
  adds 115019  executions 17477  cancels 21830  deletes 72989  replaces 20248  hidden trades 2463
  books 1  filtered 1749974  rejected 0  digest 1a9836f2d70859cc

SYM003  (35900 orders, 55 bid levels, 78 ask levels)
     bid qty        bid | ask        ask qty
      101800   115.6800 | 115.6900   3400
      296300   115.6700 | 115.7000   10000
      322300   115.6600 | 115.7100   8900
      276100   115.6500 | 115.7200   6900
      438100   115.6400 | 115.7300   2400
```

`itchreplay` options: `--threaded` for the two-thread pipeline, `--rate N` to
pace the replay at N messages per second, `--symbol SYM` (repeatable) to build
only some books, `--depth N` for more levels.

## Benchmarks

`itchbench` generates a 5-million-message, 16-symbol feed in memory and measures
each layer. One run on an Intel Core Ultra 9 275HX laptop (24 threads), Windows
11, Clang 23 `-O3`, threads not pinned:

| Measurement | Result |
|---|---|
| Replay, single thread (decode + book update) | **9.2 M messages/s** |
| Replay, feed thread → SPSC queue → book thread | **9.6 M messages/s** |
| SPSC queue alone, `uint64_t` items | 218 M items/s |
| Order book operations, mixed add/reduce/remove | 9.2 M ops/s |

| Latency | p50 | p99 | p99.9 |
|---|---|---|---|
| Single thread, decode start → book updated | 89 ns | 407 ns | 863 ns |
| Order book `add` | 54 ns | 183 ns | 295 ns |
| Order book `remove` | 91 ns | 311 ns | 439 ns |
| Threaded at 1 M msg/s, scheduled send → book updated, books pre-sized | 391 ns | 2.9 µs | 125 µs |
| Same, books not pre-sized | 391 ns | 139 µs | 918 µs |

How to read these:

- **They are from a synthetic feed, on a laptop, without core pinning or
  isolation.** Run-to-run variation is large: throughput moved between roughly
  7 and 9.6 M messages/s across runs, and the paced p99 between 3 and 17 µs.
  The medians are stable; the tails are mostly the operating system.
- **Threaded latency is only reported for a paced replay.** An unthrottled
  replay keeps the queue full, so its "latency" is just queue depth. The paced
  run measures from each message's *scheduled* send time, so a late feed thread
  counts against the result instead of being hidden.
- **Pre-sizing matters.** The last two rows differ only in whether each book's
  order pool and id index were reserved up front. Growing them on the hot path
  costs a rehash, and every message queued behind it inherits the delay.
- The single-thread and per-operation figures include the cost of the two
  clock reads that bracket each sample.

Reproduce with `./build/release/tools/itchbench`. CI also runs it on every push
and writes the output to the job summary.

## Python

```sh
cmake --preset python
cmake --build --preset python
export PYTHONPATH=$PWD/build/python/python
python examples/backtest.py
```

```python
import itchbook

feed = itchbook.generate_feed(symbols=4, messages=1_000_000, seed=42)
replayer = itchbook.Replayer.from_bytes(feed.data)   # or itchbook.Replayer("capture.itch")
replayer.on_trade(lambda t: print(t.symbol, t.price, t.qty))

while not replayer.done:
    replayer.advance_until(replayer.timestamp_ns + 1_000_000_000)   # one second of exchange time
    bid, ask = replayer.best_bid("SYM000"), replayer.best_ask("SYM000")
    print(bid.price, bid.qty, ask.price, ask.qty)
```

[`examples/backtest.py`](examples/backtest.py) runs a toy order-book-imbalance
strategy over a replay and reports its position and mark-to-mid P&L. The
matching engine is exposed as `itchbook.MatchingEngine` for simulating your own
orders.

## Using it as a library

```cpp
#include "itchbook/book_builder.hpp"
#include "itchbook/replay.hpp"

itchbook::BookBuilder builder;
builder.subscribe("AAPL");                       // optional: build only these books
builder.set_trade_callback([](const itchbook::TradePrint& t) { /* ... */ });

itchbook::ReplayOptions options;
options.threaded = true;
const itchbook::ReplayResult result = itchbook::replay_file("capture.itch", builder, options);

if (const itchbook::OrderBook* book = builder.book("AAPL")) {
  auto bid = book->best(itchbook::Side::Buy);    // std::optional<LevelView>
}
```

With CMake: `add_subdirectory(itchbook)` and link `itchbook::itchbook`.

## Correctness

Performance claims are only worth something if the book is right, so most of the
test suite is about that:

- **Differential testing.** The order book runs 300,000 random operations
  alongside a deliberately naive reference built on `std::map` and `std::list`,
  and must agree on every return value, the queue head on both sides after every
  step, and the full depth periodically. The id index gets the same treatment
  against `std::unordered_map`.
- **End-to-end digest.** The feed generator keeps its own books while it writes
  messages and records a digest of their final state. A replay of those bytes,
  through either pipeline, must arrive at the same digest.
- **Decoder checked against the specification, not just itself.** One test
  assembles an Add Order byte by byte from the published layout, independently
  of the writer used elsewhere.
- **Sanitizers.** CI runs the suite under AddressSanitizer with
  UndefinedBehaviorSanitizer, and under ThreadSanitizer for the queue and the
  threaded pipeline.
- **Platforms.** GCC and Clang on Linux in Release and Debug, MSVC on Windows,
  Apple Clang on macOS.

## Using real NASDAQ data

Nasdaq publishes sample TotalView-ITCH 5.0 captures for developers. Download
one, decompress it, and pass the file to `itchreplay` or `itchbook.Replayer`;
the framing (a two-byte big-endian length before each message) is the one this
project reads.

Exchange data is licensed. This repository contains none, the `.gitignore`
blocks common capture extensions, and you should not redistribute captures.

## Status and limitations

- **Not yet validated against a real exchange capture.** Everything here is
  tested against the published message layouts and the synthetic generator.
  Running a full-day Nasdaq sample and reconciling the books is the next step.
- File replay only. There is no MoldUDP64 or SoupBinTCP session layer, so no
  live feed, gap detection or retransmission.
- Auction and imbalance messages (cross trades, NOII) are recognised and
  skipped; the book reflects continuous trading.
- One book thread. Sharding instruments across several book threads is not
  implemented.
- The clock assumes an invariant TSC on x86-64 and falls back to
  `steady_clock` elsewhere.
- Latency numbers come from an untuned desktop OS. No core pinning, huge pages
  or kernel isolation is attempted.

The reasoning behind the data structures is in [docs/DESIGN.md](docs/DESIGN.md).

## Licence

Apache 2.0. See [LICENSE](LICENSE).
