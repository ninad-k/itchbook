// NASDAQ TotalView-ITCH 5.0 message definitions and a zero-copy decoder.
//
// The decoder is a function template over a handler type. Dispatch is resolved
// at compile time, so a handler that ignores a message type costs nothing for
// it. Handlers derive from HandlerBase and shadow the callbacks they need.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "itchbook/endian.hpp"
#include "itchbook/types.hpp"

namespace itchbook::itch {

/// Fields common to every ITCH 5.0 message.
struct Header {
  std::uint16_t locate = 0;        ///< Per-day instrument identifier.
  std::uint16_t tracking = 0;      ///< NASDAQ internal tracking number.
  std::uint64_t timestamp_ns = 0;  ///< Nanoseconds since midnight.
};

struct SystemEvent {
  Header header;
  char event_code = ' ';  ///< 'O' start of messages, 'Q' market open, 'M' market close, ...
};

struct StockDirectory {
  Header header;
  Symbol stock{};
};

struct AddOrder {
  Header header;
  OrderId ref = 0;
  Side side = Side::Buy;
  Qty shares = 0;
  Symbol stock{};
  Price price = 0;
  bool has_mpid = false;  ///< True for type 'F' (attributed order).
};

struct OrderExecuted {
  Header header;
  OrderId ref = 0;
  Qty shares = 0;
  std::uint64_t match = 0;
};

struct OrderExecutedWithPrice {
  Header header;
  OrderId ref = 0;
  Qty shares = 0;
  std::uint64_t match = 0;
  bool printable = true;
  Price price = 0;
};

struct OrderCancel {
  Header header;
  OrderId ref = 0;
  Qty shares = 0;  ///< Shares removed from the order, not shares remaining.
};

struct OrderDelete {
  Header header;
  OrderId ref = 0;
};

struct OrderReplace {
  Header header;
  OrderId original_ref = 0;
  OrderId new_ref = 0;
  Qty shares = 0;
  Price price = 0;
};

/// Execution against a non-displayed order. It never touches the visible book.
struct Trade {
  Header header;
  OrderId ref = 0;
  Side side = Side::Buy;
  Qty shares = 0;
  Symbol stock{};
  Price price = 0;
  std::uint64_t match = 0;
};

/// Size in bytes of a message of the given type, including the type byte.
/// Returns 0 for a type that ITCH 5.0 does not define.
constexpr std::size_t message_size(char type) noexcept {
  switch (type) {
    case 'S':
      return 12;  // System Event
    case 'R':
      return 39;  // Stock Directory
    case 'H':
      return 25;  // Stock Trading Action
    case 'Y':
      return 20;  // Reg SHO Restriction
    case 'L':
      return 26;  // Market Participant Position
    case 'V':
      return 35;  // MWCB Decline Level
    case 'W':
      return 12;  // MWCB Status
    case 'K':
      return 28;  // IPO Quoting Period Update
    case 'J':
      return 35;  // LULD Auction Collar
    case 'h':
      return 21;  // Operational Halt
    case 'A':
      return 36;  // Add Order
    case 'F':
      return 40;  // Add Order with MPID
    case 'E':
      return 31;  // Order Executed
    case 'C':
      return 36;  // Order Executed with Price
    case 'X':
      return 23;  // Order Cancel
    case 'D':
      return 19;  // Order Delete
    case 'U':
      return 35;  // Order Replace
    case 'P':
      return 44;  // Trade (non-cross)
    case 'Q':
      return 40;  // Cross Trade
    case 'B':
      return 19;  // Broken Trade
    case 'I':
      return 50;  // Net Order Imbalance Indicator
    case 'N':
      return 20;  // Retail Price Improvement Indicator
    case 'O':
      return 48;  // Direct Listing with Capital Raise Price Discovery
    default:
      return 0;
  }
}

enum class ParseStatus : std::uint8_t {
  Ok,
  Empty,        ///< Zero-length message.
  UnknownType,  ///< Type byte is not an ITCH 5.0 message type.
  BadLength,    ///< Length does not match the size the type requires.
};

/// Default no-op callbacks. Derive from this and declare the ones you need;
/// a callback declared in the derived class shadows the default.
struct HandlerBase {
  void on_system_event(const SystemEvent&) noexcept {}
  void on_stock_directory(const StockDirectory&) noexcept {}
  void on_add_order(const AddOrder&) noexcept {}
  void on_order_executed(const OrderExecuted&) noexcept {}
  void on_order_executed_with_price(const OrderExecutedWithPrice&) noexcept {}
  void on_order_cancel(const OrderCancel&) noexcept {}
  void on_order_delete(const OrderDelete&) noexcept {}
  void on_order_replace(const OrderReplace&) noexcept {}
  void on_trade(const Trade&) noexcept {}
  /// Any well-formed message that has no dedicated callback.
  void on_other(char /*type*/, std::span<const std::uint8_t> /*message*/) noexcept {}
};

namespace detail {

inline Header read_header(const std::uint8_t* p) noexcept {
  return Header{load_be16(p + 1), load_be16(p + 3), load_be48(p + 5)};
}

inline Symbol read_symbol(const std::uint8_t* p) noexcept {
  Symbol s;
  std::memcpy(s.data(), p, s.size());
  return s;
}

}  // namespace detail

/// Decodes one message (without its two-byte length prefix) and invokes the
/// matching handler callback. No allocation, no copies beyond the small
/// decoded struct.
template <class Handler>
ParseStatus parse_message(std::span<const std::uint8_t> msg, Handler& handler) {
  if (msg.empty()) {
    return ParseStatus::Empty;
  }
  const std::uint8_t* p = msg.data();
  const char type = static_cast<char>(p[0]);
  const std::size_t expected = message_size(type);
  if (expected == 0) {
    return ParseStatus::UnknownType;
  }
  if (msg.size() != expected) {
    return ParseStatus::BadLength;
  }

  switch (type) {
    case 'A':
    case 'F': {
      AddOrder m;
      m.header = detail::read_header(p);
      m.ref = load_be64(p + 11);
      m.side = p[19] == 'B' ? Side::Buy : Side::Sell;
      m.shares = load_be32(p + 20);
      m.stock = detail::read_symbol(p + 24);
      m.price = load_be32(p + 32);
      m.has_mpid = type == 'F';
      handler.on_add_order(m);
      break;
    }
    case 'E': {
      OrderExecuted m;
      m.header = detail::read_header(p);
      m.ref = load_be64(p + 11);
      m.shares = load_be32(p + 19);
      m.match = load_be64(p + 23);
      handler.on_order_executed(m);
      break;
    }
    case 'C': {
      OrderExecutedWithPrice m;
      m.header = detail::read_header(p);
      m.ref = load_be64(p + 11);
      m.shares = load_be32(p + 19);
      m.match = load_be64(p + 23);
      m.printable = p[31] == 'Y';
      m.price = load_be32(p + 32);
      handler.on_order_executed_with_price(m);
      break;
    }
    case 'X': {
      OrderCancel m;
      m.header = detail::read_header(p);
      m.ref = load_be64(p + 11);
      m.shares = load_be32(p + 19);
      handler.on_order_cancel(m);
      break;
    }
    case 'D': {
      OrderDelete m;
      m.header = detail::read_header(p);
      m.ref = load_be64(p + 11);
      handler.on_order_delete(m);
      break;
    }
    case 'U': {
      OrderReplace m;
      m.header = detail::read_header(p);
      m.original_ref = load_be64(p + 11);
      m.new_ref = load_be64(p + 19);
      m.shares = load_be32(p + 27);
      m.price = load_be32(p + 31);
      handler.on_order_replace(m);
      break;
    }
    case 'P': {
      Trade m;
      m.header = detail::read_header(p);
      m.ref = load_be64(p + 11);
      m.side = p[19] == 'B' ? Side::Buy : Side::Sell;
      m.shares = load_be32(p + 20);
      m.stock = detail::read_symbol(p + 24);
      m.price = load_be32(p + 32);
      m.match = load_be64(p + 36);
      handler.on_trade(m);
      break;
    }
    case 'R': {
      StockDirectory m;
      m.header = detail::read_header(p);
      m.stock = detail::read_symbol(p + 11);
      handler.on_stock_directory(m);
      break;
    }
    case 'S': {
      SystemEvent m;
      m.header = detail::read_header(p);
      m.event_code = static_cast<char>(p[11]);
      handler.on_system_event(m);
      break;
    }
    default:
      handler.on_other(type, msg);
      break;
  }
  return ParseStatus::Ok;
}

/// Iterates over a buffer in NASDAQ BinaryFILE framing, where every message is
/// preceded by a two-byte big-endian length.
class FrameCursor {
 public:
  FrameCursor() = default;
  explicit FrameCursor(std::span<const std::uint8_t> data) noexcept : data_(data) {}

  /// Yields the next message body. Returns false at the end of the buffer or
  /// when the remaining bytes do not hold a complete frame; truncated() tells
  /// the two apart.
  bool next(std::span<const std::uint8_t>& message) noexcept {
    const std::size_t remaining = data_.size() - offset_;
    if (remaining == 0) {
      return false;
    }
    if (remaining < 2) {
      truncated_ = true;
      return false;
    }
    const std::size_t length = load_be16(data_.data() + offset_);
    if (remaining - 2 < length) {
      truncated_ = true;
      return false;
    }
    message = data_.subspan(offset_ + 2, length);
    offset_ += 2 + length;
    return true;
  }

  /// Offset just past the last frame returned by next().
  [[nodiscard]] std::size_t offset() const noexcept { return offset_; }
  [[nodiscard]] bool truncated() const noexcept { return truncated_; }
  [[nodiscard]] bool at_end() const noexcept { return offset_ == data_.size(); }

 private:
  std::span<const std::uint8_t> data_;
  std::size_t offset_ = 0;
  bool truncated_ = false;
};

/// Outcome of walking a length-prefixed ITCH stream.
struct StreamResult {
  std::uint64_t messages = 0;        ///< Messages decoded successfully.
  std::uint64_t bytes_consumed = 0;  ///< Offset just past the last good message.
  ParseStatus status = ParseStatus::Ok;
  bool truncated = false;  ///< Stream ended in the middle of a message.

  [[nodiscard]] bool ok() const noexcept { return status == ParseStatus::Ok && !truncated; }
};

/// Decodes every message in a framed buffer. Stops at the first malformed
/// message and reports where.
template <class Handler>
StreamResult parse_stream(std::span<const std::uint8_t> data, Handler& handler) {
  StreamResult result;
  FrameCursor cursor(data);
  std::span<const std::uint8_t> message;
  while (cursor.next(message)) {
    const ParseStatus status = parse_message(message, handler);
    if (status != ParseStatus::Ok) {
      result.status = status;
      return result;
    }
    ++result.messages;
    result.bytes_consumed = cursor.offset();
  }
  result.truncated = cursor.truncated();
  return result;
}

}  // namespace itchbook::itch
