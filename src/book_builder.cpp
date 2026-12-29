#include "itchbook/book_builder.hpp"

#include <algorithm>

namespace itchbook {

namespace {
constexpr std::size_t kLocateSpace = 1u << 16;
}  // namespace

BookBuilder::BookBuilder(std::size_t expected_orders_per_book)
    : books_(kLocateSpace),
      symbols_(kLocateSpace, make_symbol("")),
      expected_orders_(expected_orders_per_book) {}

void BookBuilder::subscribe(std::string_view symbol) {
  const Symbol s = make_symbol(symbol);
  if (std::find(subscriptions_.begin(), subscriptions_.end(), s) == subscriptions_.end()) {
    subscriptions_.push_back(s);
  }
}

bool BookBuilder::wanted(const Symbol& symbol) const noexcept {
  return subscriptions_.empty() ||
         std::find(subscriptions_.begin(), subscriptions_.end(), symbol) != subscriptions_.end();
}

OrderBook* BookBuilder::book_for_add(std::uint16_t locate, const Symbol& symbol) {
  std::unique_ptr<OrderBook>& slot = books_[locate];
  if (!slot) {
    // Feeds captured mid-session may carry no directory message, so the first
    // add for an instrument is allowed to define it.
    if (!wanted(symbol)) {
      return nullptr;
    }
    slot = std::make_unique<OrderBook>(expected_orders_);
    symbols_[locate] = symbol;
    ++book_count_;
  }
  return slot.get();
}

void BookBuilder::report(const BookEvent& event, const Order& order, Price price, Qty qty) {
  counters_.executed_shares += qty;
  if (on_trade_) {
    TradePrint print;
    print.exchange_ts_ns = event.exchange_ts_ns;
    print.locate = event.locate;
    print.resting_side = order.side;
    print.price = price;
    print.qty = qty;
    print.displayed = true;
    on_trade_(print);
  }
}

void BookBuilder::apply(const BookEvent& event) {
  ++counters_.events;
  last_ts_ns_ = event.exchange_ts_ns;

  switch (event.type) {
    case EventType::System:
      return;

    case EventType::Directory:
      if (!books_[event.locate] && wanted(event.symbol)) {
        books_[event.locate] = std::make_unique<OrderBook>(expected_orders_);
        symbols_[event.locate] = event.symbol;
        ++book_count_;
      }
      return;

    case EventType::Add: {
      OrderBook* book = book_for_add(event.locate, event.symbol);
      if (book == nullptr) {
        ++counters_.filtered;
        return;
      }
      ++counters_.adds;
      if (!book->add(event.order_id, event.side, event.price, event.qty)) {
        ++counters_.rejected;
      }
      return;
    }

    case EventType::Trade:
      if (!books_[event.locate]) {
        ++counters_.filtered;
        return;
      }
      ++counters_.trades;
      if (on_trade_) {
        TradePrint print;
        print.exchange_ts_ns = event.exchange_ts_ns;
        print.locate = event.locate;
        print.resting_side = event.side;
        print.price = event.price;
        print.qty = event.qty;
        print.displayed = false;
        on_trade_(print);
      }
      return;

    default:
      break;
  }

  // Everything below refers to an existing order by id.
  OrderBook* book = books_[event.locate].get();
  if (book == nullptr) {
    // With a subscription this is another instrument's traffic. Without one it
    // is an event for an instrument we never saw an add for.
    if (subscriptions_.empty()) {
      ++counters_.rejected;
    } else {
      ++counters_.filtered;
    }
    return;
  }

  switch (event.type) {
    case EventType::Execute:
    case EventType::ExecuteWithPrice: {
      ++counters_.executions;
      const Order* order = book->find(event.order_id);
      if (order == nullptr) {
        ++counters_.rejected;
        return;
      }
      const Price price = event.type == EventType::Execute ? order->price : event.price;
      const Qty qty = std::min(event.qty, order->qty);
      report(event, *order, price, qty);
      book->reduce(event.order_id, event.qty);
      return;
    }
    case EventType::Cancel:
      ++counters_.cancels;
      if (!book->reduce(event.order_id, event.qty)) {
        ++counters_.rejected;
      }
      return;
    case EventType::Delete:
      ++counters_.deletes;
      if (!book->remove(event.order_id)) {
        ++counters_.rejected;
      }
      return;
    case EventType::Replace:
      ++counters_.replaces;
      if (!book->replace(event.order_id, event.new_order_id, event.price, event.qty)) {
        ++counters_.rejected;
      }
      return;
    default:
      return;
  }
}

const OrderBook* BookBuilder::book(std::string_view symbol) const noexcept {
  const std::optional<std::uint16_t> locate = locate_of(symbol);
  return locate ? books_[*locate].get() : nullptr;
}

std::optional<std::uint16_t> BookBuilder::locate_of(std::string_view symbol) const noexcept {
  const Symbol wanted_symbol = make_symbol(symbol);
  for (std::size_t locate = 0; locate < books_.size(); ++locate) {
    if (books_[locate] && symbols_[locate] == wanted_symbol) {
      return static_cast<std::uint16_t>(locate);
    }
  }
  return std::nullopt;
}

std::vector<std::string> BookBuilder::symbols() const {
  std::vector<std::string> out;
  out.reserve(book_count_);
  for (std::size_t locate = 0; locate < books_.size(); ++locate) {
    if (books_[locate]) {
      out.push_back(to_string(symbols_[locate]));
    }
  }
  return out;
}

std::uint64_t combine_digest(std::uint64_t accumulated, std::uint16_t locate,
                             std::uint64_t book_digest) noexcept {
  // splitmix64 finaliser over the pair, folded into the running value.
  std::uint64_t x =
      book_digest + 0x9E37'79B9'7F4A'7C15ull * (static_cast<std::uint64_t>(locate) + 1);
  x = (x ^ (x >> 30)) * 0xBF58'476D'1CE4'E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D0'49BB'1331'11EBull;
  x ^= x >> 31;
  return (accumulated ^ x) * 0x0000'0100'0000'01B3ull;
}

std::uint64_t BookBuilder::digest() const noexcept {
  std::uint64_t accumulated = kDigestSeed;
  for (std::size_t locate = 0; locate < books_.size(); ++locate) {
    if (books_[locate]) {
      accumulated =
          combine_digest(accumulated, static_cast<std::uint16_t>(locate), books_[locate]->digest());
    }
  }
  return accumulated;
}

}  // namespace itchbook
