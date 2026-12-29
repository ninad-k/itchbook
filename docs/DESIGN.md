# Design notes

This document explains the decisions that are not obvious from the code, and
what was measured or traded away for each.

## Pipeline

```
capture bytes ──► FrameCursor ──► parse_message ──► EventDecoder ──► BookEvent ──► BookBuilder ──► OrderBook
   (mmap)         length prefix    static dispatch    ITCH → neutral    (≤ 64 B)     per-locate
```

The boundary that matters is `BookEvent`. Everything to its left knows the wire
format and nothing about books; everything to its right knows books and nothing
about ITCH. `BookEvent` is trivially copyable and fits in one cache line, so it
is also the unit that crosses the thread boundary in the threaded pipeline.
Adding another order-by-order feed means writing another adapter that emits
`BookEvent`, not touching the book.

## Decoding

- **Zero-copy.** The capture is memory-mapped and each message is decoded in
  place from a `std::span`. Fields are read with explicit big-endian loads built
  from byte shifts, which compilers reduce to a load and a `bswap`. There is no
  `reinterpret_cast` to packed structs, so there is no alignment or aliasing
  undefined behaviour and the code is endian-independent.
- **Static dispatch.** `parse_message` is a template over the handler type. A
  handler derives from `HandlerBase` and overrides only the callbacks it wants;
  the rest are empty inline functions that vanish. There are no virtual calls on
  the per-message path.
- **Every length is checked.** A message whose length does not match its type is
  rejected with `BadLength` before any field is read, and a capture that ends
  mid-message is reported as truncated with the offset of the last good byte.
  The decoder never reads past the buffer on malformed input.

## Order book

The book has three parts.

**Order pool.** Orders live in one contiguous `std::vector<Order>` and refer to
each other by 32-bit index, not pointer. Freed slots go on a free list and are
reused. An `Order` is 32 bytes: id, price, quantity, two links and a side. After
warm-up, adding an order allocates nothing.

**Price levels.** Each side is a `std::vector` of levels sorted so that the
*best* price is at the back: bids ascending, asks descending. Each level holds
its price, total quantity, order count, and the head and tail of an intrusive
doubly-linked FIFO of orders.

- Almost all activity is within a few ticks of the touch. Lookup probes the last
  eight levels linearly, which is one or two cache lines, before falling back to
  binary search.
- Creating or deleting the best level is a `push_back` or `pop_back`. Inserting
  deeper in the book shifts the levels after it, but those are the few levels
  nearer the touch.
- The alternative, `std::map<Price, Level>`, is O(log n) with a pointer chase
  and a likely cache miss per step, and allocates per level. For books of tens
  to a few hundred levels the sorted array wins comfortably. A direct-indexed
  ladder (an array with one slot per tick) would be faster still, but needs a
  bounded price range and a known tick size per instrument, which a generic
  ITCH book does not have.

**Order index.** Cancels, executions and replaces arrive by order id, so id
lookup is on the hot path for most messages. `OrderIndexMap` is an
open-addressing table from 64-bit id to 32-bit pool index with linear probing,
Fibonacci hashing, a maximum load factor of one half, and backward-shift
deletion (no tombstones, so performance does not degrade as orders churn).
`std::unordered_map` would cost an allocation per order and a pointer chase per
lookup.

**Priority.** Reducing an order's quantity keeps its place in the queue.
Replacing it moves it to the back of the new level, as the exchange does.

**Digest.** `OrderBook::digest()` hashes the aggregated state of both sides. It
depends on state only, not on the history that produced it or on order ids,
which is what lets a replayed book be compared with the generator's.

## Matching engine

An ITCH feed reports what the exchange has already matched, so rebuilding a book
from it involves no matching. `MatchingEngine` is the complementary piece for
simulation: it accepts limit and market orders, crosses them against the resting
side in price-time order, and reports fills at the resting order's price. It
reuses `OrderBook` unchanged.

## SPSC queue

A bounded ring buffer for exactly one producer and one consumer.

- The producer owns `tail`, the consumer owns `head`. Each is atomic, written
  with `release` and read by the other side with `acquire`. That is the only
  synchronisation; there are no locks and no compare-and-swap loops, so both
  operations are wait-free.
- Each side keeps a private cached copy of the other side's index and re-reads
  the real one only when the cache says the queue is full (producer) or empty
  (consumer). In the steady state a push or pop touches only its own cache line.
- `head` and `tail` are aligned to separate 64-byte cache lines to avoid false
  sharing. A fixed constant is used instead of
  `std::hardware_destructive_interference_size`, whose value can change with
  compiler flags and so is not safe in a header that defines layout.
- Capacity is a power of two so wrapping is a mask. Indices are free-running and
  never reset, which makes full and empty unambiguous without wasting a slot.
- `consume` hands a batch of items to a callback and publishes `head` once for
  the whole batch.

## Threaded pipeline

The feed thread decodes and pushes `BookEvent`s; the book thread drains them in
batches and applies them. Both spin (with a pause instruction) when they have
nothing to do, which is what a latency-sensitive feed handler does and why this
mode occupies two cores.

Shutdown is ordered so that nothing is lost: the feed thread publishes its last
event, then sets a `done` flag; the book thread, on seeing an empty queue and
the flag, drains once more before exiting.

Splitting the work across threads does not make this replay much faster, because
decoding is cheap compared with the book update and the two stages cannot both
be the bottleneck. The point of the split is isolation: the thread that reads
the network (here, the file) never waits on book maintenance or on whatever
consumes the book.

## Measuring latency

- **Clock.** `rdtsc` on x86-64, calibrated once against `steady_clock`. It costs
  a few nanoseconds and resolves below one, where some standard-library steady
  clocks tick in 100 ns steps.
- **Sampling.** Reading the clock on every message would dominate the cost of
  the message, so latency is taken on every Nth one.
- **Histogram.** Values below 64 are exact; above that each power of two is
  split into 32 buckets, giving about 3% relative error at any magnitude in a
  fixed 15 KB, with no allocation when recording.
- **Pacing and coordinated omission.** Replaying as fast as possible fills the
  queue, and the measured "latency" becomes queue depth. A paced replay releases
  messages on a fixed schedule and measures from the *scheduled* release time.
  If the feed thread is late, the lateness is included. Measuring from the
  actual release time would silently drop exactly the delays worth knowing
  about.
- **Warm-up.** The benchmark excludes the first tenth of the run from latency
  statistics so that one-off costs such as first-touch page faults on freshly
  allocated books do not masquerade as steady-state tail latency.

## Synthetic feed

Real captures are large and their redistribution is restricted, so tests and
benchmarks run on a generated feed. The generator maintains real order books as
it writes, which guarantees that every message is valid: it never cancels an
order that is not live, executions hit the order that actually has priority, and
passive orders never cross. It uses its own small random number generator
instead of `<random>` distributions, so the same seed gives the same bytes on
every compiler and platform.

The order flow is statistically crude (uniform choices, geometric depth, a mid
price that drifts with trades). It is good for exercising code paths and
measuring throughput. It is not a model of a market, and strategy results on it
mean nothing.

## What I would do next

1. Reconcile against a full-day Nasdaq sample capture.
2. Add a MoldUDP64 reader with sequence-gap detection.
3. Shard instruments across several book threads, one SPSC queue each.
4. Pin threads and measure on an isolated Linux core, with huge pages for the
   order pools.
5. Add a tick-indexed ladder book as an alternative for instruments with a known
   price band, and benchmark it against the sorted-array book.
