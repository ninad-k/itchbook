#include "itchbook/generator.hpp"

#include <algorithm>
#include <memory>
#include <string>

#include "itchbook/book_builder.hpp"
#include "itchbook/itch_writer.hpp"
#include "itchbook/order_book.hpp"

namespace itchbook {

namespace {

/// splitmix64. Hand-rolled so that output does not depend on the standard
/// library's distribution implementations.
class Rng {
 public:
  explicit Rng(std::uint64_t seed) noexcept : state_(seed) {}

  std::uint64_t next() noexcept {
    std::uint64_t z = (state_ += 0x9E37'79B9'7F4A'7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58'476D'1CE4'E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D0'49BB'1331'11EBull;
    return z ^ (z >> 31);
  }

  /// Uniform value in [0, bound). The modulo bias is irrelevant here.
  std::uint64_t below(std::uint64_t bound) noexcept { return next() % bound; }

 private:
  std::uint64_t state_;
};

constexpr Price kTick = 100;            // one cent
constexpr Price kMinMid = 200 * kTick;  // keep prices comfortably positive
constexpr std::uint64_t kSessionStartNs = 34'200ull * 1'000'000'000ull;  // 09:30:00

struct Instrument {
  Symbol symbol{};
  std::uint16_t locate = 0;
  Price mid = 0;
  OrderBook book;
  std::vector<OrderId> live;  // may hold ids that have since been filled
};

std::string symbol_name(std::uint32_t index) {
  // SYM000, SYM001, ...
  std::string name = "SYM000";
  name[3] = static_cast<char>('0' + (index / 100) % 10);
  name[4] = static_cast<char>('0' + (index / 10) % 10);
  name[5] = static_cast<char>('0' + index % 10);
  return name;
}

class Generator {
 public:
  explicit Generator(const GeneratorOptions& options)
      : rng_(options.seed), writer_(feed_.data), options_(options) {
    const std::uint32_t count = std::clamp<std::uint32_t>(options.symbols, 1, 1000);
    instruments_.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
      auto instrument = std::make_unique<Instrument>();
      const std::string name = symbol_name(i);
      instrument->symbol = make_symbol(name);
      instrument->locate = static_cast<std::uint16_t>(i + 1);
      instrument->mid = 100 * kPriceScale + i * 5 * kPriceScale;
      instruments_.push_back(std::move(instrument));
      feed_.symbols.push_back(name);
    }
    // 2 bytes of framing plus roughly 30 bytes per message on average.
    feed_.data.reserve(static_cast<std::size_t>(options.messages) * 34 + 64 * count + 64);
  }

  GeneratedFeed run() {
    writer_.system_event(header(0), 'O');
    ++feed_.messages;
    for (const auto& instrument : instruments_) {
      writer_.stock_directory(header(instrument->locate), instrument->symbol);
      ++feed_.messages;
    }
    writer_.system_event(header(0), 'Q');
    ++feed_.messages;

    for (std::uint64_t i = 0; i < options_.messages; ++i) {
      emit_one(*instruments_[rng_.below(instruments_.size())]);
      ++feed_.messages;
    }

    writer_.system_event(header(0), 'M');
    ++feed_.messages;

    std::uint64_t digest = kDigestSeed;
    for (const auto& instrument : instruments_) {
      digest = combine_digest(digest, instrument->locate, instrument->book.digest());
    }
    feed_.digest = digest;
    return std::move(feed_);
  }

 private:
  itch::Header header(std::uint16_t locate) {
    timestamp_ns_ += 1 + rng_.below(2'000);
    return itch::Header{locate, 0, timestamp_ns_};
  }

  Qty random_qty() { return static_cast<Qty>(100 * (1 + rng_.below(10))); }

  /// A passive price a few ticks from the mid that does not cross the book.
  Price passive_price(const Instrument& instrument, Side side) {
    std::uint32_t ticks_away = 1;
    while (ticks_away < 40 && rng_.below(100) < 60) {
      ++ticks_away;
    }
    if (side == Side::Buy) {
      Price price = instrument.mid - ticks_away * kTick;
      if (const auto ask = instrument.book.best(Side::Sell); ask && price >= ask->price) {
        price = ask->price - kTick;
      }
      return price;
    }
    Price price = instrument.mid + ticks_away * kTick;
    if (const auto bid = instrument.book.best(Side::Buy); bid && price <= bid->price) {
      price = bid->price + kTick;
    }
    return price;
  }

  /// Picks a random live order, discarding stale ids as it finds them.
  /// Returns the index into `live`, or SIZE_MAX if nothing is live.
  std::size_t pick_live(Instrument& instrument) {
    std::vector<OrderId>& live = instrument.live;
    while (!live.empty()) {
      const std::size_t index = static_cast<std::size_t>(rng_.below(live.size()));
      if (instrument.book.find(live[index]) != nullptr) {
        return index;
      }
      live[index] = live.back();
      live.pop_back();
    }
    return static_cast<std::size_t>(-1);
  }

  void add(Instrument& instrument) {
    const Side side = rng_.below(2) == 0 ? Side::Buy : Side::Sell;
    const Price price = passive_price(instrument, side);
    const Qty qty = random_qty();
    const OrderId id = next_order_id_++;
    instrument.book.add(id, side, price, qty);
    instrument.live.push_back(id);
    writer_.add_order(header(instrument.locate), id, side, qty, instrument.symbol, price);
  }

  void remove(Instrument& instrument, std::size_t index) {
    const OrderId id = instrument.live[index];
    instrument.book.remove(id);
    instrument.live[index] = instrument.live.back();
    instrument.live.pop_back();
    writer_.order_delete(header(instrument.locate), id);
  }

  void cancel_partial(Instrument& instrument, std::size_t index) {
    const OrderId id = instrument.live[index];
    const Qty open = instrument.book.find(id)->qty;
    if (open <= 100) {
      remove(instrument, index);
      return;
    }
    const Qty lots = open / 100;
    const Qty cancelled = static_cast<Qty>(100 * (1 + rng_.below(lots - 1)));
    instrument.book.reduce(id, cancelled);
    writer_.order_cancel(header(instrument.locate), id, cancelled);
  }

  void replace(Instrument& instrument, std::size_t index) {
    const OrderId old_id = instrument.live[index];
    const Side side = instrument.book.find(old_id)->side;
    // Take the old order out first so its own price cannot block the new one.
    const OrderId new_id = next_order_id_++;
    const Qty qty = random_qty();
    instrument.book.remove(old_id);
    const Price price = passive_price(instrument, side);
    instrument.book.add(new_id, side, price, qty);
    instrument.live[index] = new_id;
    writer_.order_replace(header(instrument.locate), old_id, new_id, qty, price);
  }

  void execute(Instrument& instrument) {
    const Side side = rng_.below(2) == 0 ? Side::Buy : Side::Sell;
    const Order* resting = instrument.book.front(side);
    if (resting == nullptr) {
      add(instrument);
      return;
    }
    const OrderId id = resting->id;
    const Price price = resting->price;
    const Qty qty = std::min<Qty>(resting->qty, static_cast<Qty>(100 * (1 + rng_.below(3))));
    const std::uint64_t match = next_match_++;

    instrument.book.reduce(id, qty);
    if (rng_.below(5) == 0) {
      writer_.order_executed_with_price(header(instrument.locate), id, qty, match, true, price);
    } else {
      writer_.order_executed(header(instrument.locate), id, qty, match);
    }

    // Trades move the market: lifting offers nudges the mid up, hitting bids
    // nudges it down.
    if (rng_.below(4) == 0) {
      if (side == Side::Sell) {
        instrument.mid += kTick;
      } else if (instrument.mid > kMinMid) {
        instrument.mid -= kTick;
      }
    }
  }

  void hidden_trade(Instrument& instrument) {
    const Side side = rng_.below(2) == 0 ? Side::Buy : Side::Sell;
    writer_.trade(header(instrument.locate), 0, side, random_qty(), instrument.symbol,
                  instrument.mid, next_match_++);
  }

  void emit_one(Instrument& instrument) {
    const std::uint64_t roll = rng_.below(100);
    if (roll < 46) {
      add(instrument);
      return;
    }
    if (roll >= 92) {
      if (roll == 99) {
        hidden_trade(instrument);
      } else {
        execute(instrument);
      }
      return;
    }
    const std::size_t index = pick_live(instrument);
    if (index == static_cast<std::size_t>(-1)) {
      add(instrument);
    } else if (roll < 74) {
      remove(instrument, index);
    } else if (roll < 84) {
      cancel_partial(instrument, index);
    } else {
      replace(instrument, index);
    }
  }

  GeneratedFeed feed_;
  Rng rng_;
  itch::Writer writer_;
  GeneratorOptions options_;
  std::vector<std::unique_ptr<Instrument>> instruments_;
  std::uint64_t timestamp_ns_ = kSessionStartNs;
  OrderId next_order_id_ = 1;
  std::uint64_t next_match_ = 1;
};

}  // namespace

GeneratedFeed generate_feed(const GeneratorOptions& options) {
  Generator generator(options);
  return generator.run();
}

}  // namespace itchbook
