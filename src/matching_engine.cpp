#include "itchbook/matching_engine.hpp"

#include <algorithm>

namespace itchbook {

Qty MatchingEngine::match(OrderId id, Side side, Qty qty, bool has_limit, Price limit) {
  const Side passive_side = opposite(side);
  Qty remaining = qty;
  while (remaining > 0) {
    const Order* top = book_.front(passive_side);
    if (top == nullptr) {
      break;
    }
    if (has_limit) {
      const bool crosses = side == Side::Buy ? top->price <= limit : top->price >= limit;
      if (!crosses) {
        break;
      }
    }

    // Copy before reducing: a full fill frees the resting order's slot.
    Fill fill;
    fill.resting_id = top->id;
    fill.aggressor_id = id;
    fill.aggressor_side = side;
    fill.price = top->price;
    fill.qty = std::min(remaining, top->qty);

    book_.reduce(fill.resting_id, fill.qty);
    remaining -= fill.qty;
    if (on_fill_) {
      on_fill_(fill);
    }
  }
  return qty - remaining;
}

SubmitResult MatchingEngine::submit_limit(OrderId id, Side side, Price price, Qty qty) {
  SubmitResult result;
  if (qty == 0 || book_.find(id) != nullptr) {
    return result;
  }
  result.accepted = true;
  result.filled = match(id, side, qty, true, price);
  result.resting = qty - result.filled;
  if (result.resting > 0) {
    book_.add(id, side, price, result.resting);
  }
  return result;
}

SubmitResult MatchingEngine::submit_market(OrderId id, Side side, Qty qty) {
  SubmitResult result;
  if (qty == 0 || book_.find(id) != nullptr) {
    return result;
  }
  result.accepted = true;
  result.filled = match(id, side, qty, false, 0);
  return result;
}

SubmitResult MatchingEngine::modify(OrderId id, Price new_price, Qty new_qty) {
  SubmitResult result;
  const Order* order = book_.find(id);
  if (order == nullptr || new_qty == 0) {
    return result;
  }
  if (new_price == order->price && new_qty <= order->qty) {
    if (new_qty < order->qty) {
      book_.reduce(id, order->qty - new_qty);
    }
    result.accepted = true;
    result.resting = new_qty;
    return result;
  }
  const Side side = order->side;
  book_.remove(id);
  return submit_limit(id, side, new_price, new_qty);
}

}  // namespace itchbook
