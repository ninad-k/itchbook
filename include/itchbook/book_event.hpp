// Feed-neutral order book events and the ITCH adapter that produces them.
//
// The book builder consumes BookEvent, not ITCH messages. That keeps wire
// decoding and book maintenance on opposite sides of a plain-data boundary,
// which is exactly where the lock-free queue sits in the threaded pipeline,
// and it means another feed only needs its own small adapter.
#pragma once

#include <cstdint>
#include <type_traits>

#include "itchbook/itch.hpp"
#include "itchbook/types.hpp"

namespace itchbook {

enum class EventType : std::uint8_t {
  System,     ///< Session event; `code` holds the ITCH event code.
  Directory,  ///< Instrument definition: binds `locate` to `symbol`.
  Add,
  Execute,           ///< Execution at the resting order's price.
  ExecuteWithPrice,  ///< Execution at `price`, which may differ from the order's.
  Cancel,            ///< Partial cancel of `qty` shares.
  Delete,
  Replace,  ///< `order_id` is replaced by `new_order_id`.
  Trade,    ///< Non-displayed execution. Does not change the book.
};

struct BookEvent {
  std::uint64_t exchange_ts_ns = 0;  ///< Exchange timestamp, nanoseconds since midnight.
  std::uint64_t recv_ticks = 0;      ///< Local Clock tick at decode, or 0 if not sampled.
  OrderId order_id = 0;
  OrderId new_order_id = 0;
  Symbol symbol{};
  Price price = 0;
  Qty qty = 0;
  std::uint16_t locate = 0;
  EventType type = EventType::System;
  Side side = Side::Buy;
  char code = ' ';
};

static_assert(std::is_trivially_copyable_v<BookEvent>);
static_assert(sizeof(BookEvent) <= 64, "BookEvent should fit in one cache line");

namespace itch {

/// ITCH handler that converts messages to BookEvents and forwards each one to
/// a sink callable. Set `recv_ticks` before decoding a message to stamp the
/// event it produces.
template <class Sink>
class EventDecoder : public HandlerBase {
 public:
  explicit EventDecoder(Sink& sink) noexcept : sink_(sink) {}

  std::uint64_t recv_ticks = 0;

  void on_system_event(const SystemEvent& m) {
    BookEvent e = make(m.header, EventType::System);
    e.code = m.event_code;
    sink_(e);
  }

  void on_stock_directory(const StockDirectory& m) {
    BookEvent e = make(m.header, EventType::Directory);
    e.symbol = m.stock;
    sink_(e);
  }

  void on_add_order(const AddOrder& m) {
    BookEvent e = make(m.header, EventType::Add);
    e.order_id = m.ref;
    e.side = m.side;
    e.qty = m.shares;
    e.price = m.price;
    e.symbol = m.stock;
    sink_(e);
  }

  void on_order_executed(const OrderExecuted& m) {
    BookEvent e = make(m.header, EventType::Execute);
    e.order_id = m.ref;
    e.qty = m.shares;
    sink_(e);
  }

  void on_order_executed_with_price(const OrderExecutedWithPrice& m) {
    BookEvent e = make(m.header, EventType::ExecuteWithPrice);
    e.order_id = m.ref;
    e.qty = m.shares;
    e.price = m.price;
    e.code = m.printable ? 'Y' : 'N';
    sink_(e);
  }

  void on_order_cancel(const OrderCancel& m) {
    BookEvent e = make(m.header, EventType::Cancel);
    e.order_id = m.ref;
    e.qty = m.shares;
    sink_(e);
  }

  void on_order_delete(const OrderDelete& m) {
    BookEvent e = make(m.header, EventType::Delete);
    e.order_id = m.ref;
    sink_(e);
  }

  void on_order_replace(const OrderReplace& m) {
    BookEvent e = make(m.header, EventType::Replace);
    e.order_id = m.original_ref;
    e.new_order_id = m.new_ref;
    e.qty = m.shares;
    e.price = m.price;
    sink_(e);
  }

  void on_trade(const Trade& m) {
    BookEvent e = make(m.header, EventType::Trade);
    e.order_id = m.ref;
    e.side = m.side;
    e.qty = m.shares;
    e.price = m.price;
    e.symbol = m.stock;
    sink_(e);
  }

 private:
  BookEvent make(const Header& h, EventType type) const noexcept {
    BookEvent e;
    e.exchange_ts_ns = h.timestamp_ns;
    e.recv_ticks = recv_ticks;
    e.locate = h.locate;
    e.type = type;
    return e;
  }

  Sink& sink_;
};

}  // namespace itch
}  // namespace itchbook
