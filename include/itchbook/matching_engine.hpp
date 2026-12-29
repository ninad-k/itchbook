// Price-time priority matching engine built on OrderBook.
//
// ITCH is an order-by-order feed of what the exchange has already matched, so
// rebuilding a book from it needs no matching logic. This engine is the other
// half: it accepts new orders, crosses them against the resting book and
// reports fills. It is what a backtest uses to simulate its own executions.
#pragma once

#include <functional>

#include "itchbook/order_book.hpp"
#include "itchbook/types.hpp"

namespace itchbook {

struct Fill {
  OrderId resting_id = 0;
  OrderId aggressor_id = 0;
  Side aggressor_side = Side::Buy;
  Price price = 0;  ///< Always the resting order's price.
  Qty qty = 0;
};

struct SubmitResult {
  bool accepted = false;
  Qty filled = 0;
  Qty resting = 0;  ///< Quantity left on the book after matching.
};

class MatchingEngine {
 public:
  using FillCallback = std::function<void(const Fill&)>;

  explicit MatchingEngine(std::size_t expected_orders = 1024) : book_(expected_orders) {}

  void set_fill_callback(FillCallback callback) { on_fill_ = std::move(callback); }

  /// Matches against the opposite side while the limit price allows, then
  /// rests any remainder. Rejected if the id is live or the quantity is zero.
  SubmitResult submit_limit(OrderId id, Side side, Price price, Qty qty);

  /// Matches against the opposite side at any price. Any remainder is
  /// cancelled, never rested.
  SubmitResult submit_market(OrderId id, Side side, Qty qty);

  bool cancel(OrderId id) { return book_.remove(id); }

  /// Changes a resting order. Reducing quantity at the same price keeps queue
  /// priority; any other change re-enters the order, which may match.
  SubmitResult modify(OrderId id, Price new_price, Qty new_qty);

  [[nodiscard]] const OrderBook& book() const noexcept { return book_; }

 private:
  Qty match(OrderId id, Side side, Qty qty, bool has_limit, Price limit);

  OrderBook book_;
  FillCallback on_fill_;
};

}  // namespace itchbook
