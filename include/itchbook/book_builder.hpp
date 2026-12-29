// Maintains one OrderBook per instrument from a stream of BookEvents.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "itchbook/book_event.hpp"
#include "itchbook/order_book.hpp"
#include "itchbook/types.hpp"

namespace itchbook {

/// One execution reported by the feed.
struct TradePrint {
  std::uint64_t exchange_ts_ns = 0;
  std::uint16_t locate = 0;
  Side resting_side = Side::Buy;
  Price price = 0;
  Qty qty = 0;
  bool displayed = true;  ///< False for executions against non-displayed orders.
};

class BookBuilder {
 public:
  using TradeCallback = std::function<void(const TradePrint&)>;

  struct Counters {
    std::uint64_t events = 0;
    std::uint64_t adds = 0;
    std::uint64_t executions = 0;
    std::uint64_t cancels = 0;
    std::uint64_t deletes = 0;
    std::uint64_t replaces = 0;
    std::uint64_t trades = 0;
    std::uint64_t executed_shares = 0;
    std::uint64_t filtered = 0;  ///< Events for instruments outside the subscription.
    std::uint64_t rejected = 0;  ///< Events the book refused, e.g. an unknown order id.
  };

  /// `expected_orders_per_book` pre-sizes each book's order pool and id index.
  /// Sizing it to the peak number of resting orders removes reallocation and
  /// rehash pauses from the hot path.
  explicit BookBuilder(std::size_t expected_orders_per_book = 1024);

  /// Restricts book building to the given symbols. With no subscriptions every
  /// instrument is built. Call before feeding events.
  void subscribe(std::string_view symbol);

  void set_trade_callback(TradeCallback callback) { on_trade_ = std::move(callback); }

  void apply(const BookEvent& event);

  [[nodiscard]] const OrderBook* book(std::uint16_t locate) const noexcept {
    return books_[locate].get();
  }
  [[nodiscard]] const OrderBook* book(std::string_view symbol) const noexcept;
  [[nodiscard]] std::optional<std::uint16_t> locate_of(std::string_view symbol) const noexcept;

  /// Symbol bound to a locate code. Blank if the locate has no book.
  [[nodiscard]] const Symbol& symbol_of(std::uint16_t locate) const noexcept {
    return symbols_[locate];
  }

  /// Symbols that currently have a book, in locate order.
  [[nodiscard]] std::vector<std::string> symbols() const;

  [[nodiscard]] const Counters& counters() const noexcept { return counters_; }
  [[nodiscard]] std::size_t book_count() const noexcept { return book_count_; }
  [[nodiscard]] std::uint64_t last_exchange_ts_ns() const noexcept { return last_ts_ns_; }

  /// Deterministic hash over every book. Equal digests mean equal aggregated
  /// state across all instruments.
  [[nodiscard]] std::uint64_t digest() const noexcept;

 private:
  OrderBook* book_for_add(std::uint16_t locate, const Symbol& symbol);
  [[nodiscard]] bool wanted(const Symbol& symbol) const noexcept;
  void report(const BookEvent& event, const Order& order, Price price, Qty qty);

  // Indexed directly by stock locate, which is a 16-bit value.
  std::vector<std::unique_ptr<OrderBook>> books_;
  std::vector<Symbol> symbols_;
  std::vector<Symbol> subscriptions_;
  std::size_t expected_orders_ = 1024;
  std::size_t book_count_ = 0;
  std::uint64_t last_ts_ns_ = 0;
  Counters counters_;
  TradeCallback on_trade_;
};

/// Folds one book's digest into a running multi-book digest. Exposed so that
/// other code holding books (the feed generator, tests) can compute a digest
/// comparable with BookBuilder::digest().
[[nodiscard]] std::uint64_t combine_digest(std::uint64_t accumulated, std::uint16_t locate,
                                           std::uint64_t book_digest) noexcept;

inline constexpr std::uint64_t kDigestSeed = 0x9E37'79B9'7F4A'7C15ull;

}  // namespace itchbook
