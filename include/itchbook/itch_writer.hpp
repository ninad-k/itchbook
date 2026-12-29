// Encoder for the subset of ITCH 5.0 that affects the visible order book.
//
// Used by the synthetic feed generator and by tests. Output is in NASDAQ
// BinaryFILE framing: each message is preceded by a two-byte big-endian length.
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "itchbook/endian.hpp"
#include "itchbook/itch.hpp"
#include "itchbook/types.hpp"

namespace itchbook::itch {

class Writer {
 public:
  explicit Writer(std::vector<std::uint8_t>& out) : out_(out) {}

  void system_event(const Header& h, char event_code) {
    std::uint8_t* p = begin('S', h);
    p[11] = static_cast<std::uint8_t>(event_code);
  }

  void stock_directory(const Header& h, const Symbol& stock) {
    std::uint8_t* p = begin('R', h);
    std::memcpy(p + 11, stock.data(), stock.size());
    p[19] = 'Q';              // market category
    p[20] = 'N';              // financial status
    store_be32(p + 21, 100);  // round lot size
    p[25] = 'N';              // round lots only
    p[26] = 'C';              // issue classification
    p[27] = 'Z';              // issue sub-type
    p[28] = ' ';
    p[29] = 'P';            // authenticity
    p[30] = 'N';            // short sale threshold
    p[31] = 'N';            // IPO flag
    p[32] = '1';            // LULD tier
    p[33] = 'N';            // ETP flag
    store_be32(p + 34, 0);  // ETP leverage factor
    p[38] = 'N';            // inverse indicator
  }

  void add_order(const Header& h, OrderId ref, Side side, Qty shares, const Symbol& stock,
                 Price price) {
    std::uint8_t* p = begin('A', h);
    store_be64(p + 11, ref);
    p[19] = side == Side::Buy ? 'B' : 'S';
    store_be32(p + 20, shares);
    std::memcpy(p + 24, stock.data(), stock.size());
    store_be32(p + 32, price);
  }

  void order_executed(const Header& h, OrderId ref, Qty shares, std::uint64_t match) {
    std::uint8_t* p = begin('E', h);
    store_be64(p + 11, ref);
    store_be32(p + 19, shares);
    store_be64(p + 23, match);
  }

  void order_executed_with_price(const Header& h, OrderId ref, Qty shares, std::uint64_t match,
                                 bool printable, Price price) {
    std::uint8_t* p = begin('C', h);
    store_be64(p + 11, ref);
    store_be32(p + 19, shares);
    store_be64(p + 23, match);
    p[31] = printable ? 'Y' : 'N';
    store_be32(p + 32, price);
  }

  void order_cancel(const Header& h, OrderId ref, Qty cancelled_shares) {
    std::uint8_t* p = begin('X', h);
    store_be64(p + 11, ref);
    store_be32(p + 19, cancelled_shares);
  }

  void order_delete(const Header& h, OrderId ref) {
    std::uint8_t* p = begin('D', h);
    store_be64(p + 11, ref);
  }

  void order_replace(const Header& h, OrderId original_ref, OrderId new_ref, Qty shares,
                     Price price) {
    std::uint8_t* p = begin('U', h);
    store_be64(p + 11, original_ref);
    store_be64(p + 19, new_ref);
    store_be32(p + 27, shares);
    store_be32(p + 31, price);
  }

  void trade(const Header& h, OrderId ref, Side side, Qty shares, const Symbol& stock, Price price,
             std::uint64_t match) {
    std::uint8_t* p = begin('P', h);
    store_be64(p + 11, ref);
    p[19] = side == Side::Buy ? 'B' : 'S';
    store_be32(p + 20, shares);
    std::memcpy(p + 24, stock.data(), stock.size());
    store_be32(p + 32, price);
    store_be64(p + 36, match);
  }

 private:
  /// Appends the length prefix and a zero-filled message of the right size,
  /// writes the common header, and returns a pointer to the type byte.
  std::uint8_t* begin(char type, const Header& h) {
    const std::size_t size = message_size(type);
    const std::size_t start = out_.size();
    out_.resize(start + 2 + size, 0);
    std::uint8_t* frame = out_.data() + start;
    store_be16(frame, static_cast<std::uint16_t>(size));
    std::uint8_t* p = frame + 2;
    p[0] = static_cast<std::uint8_t>(type);
    store_be16(p + 1, h.locate);
    store_be16(p + 3, h.tracking);
    store_be48(p + 5, h.timestamp_ns);
    return p;
  }

  std::vector<std::uint8_t>& out_;
};

}  // namespace itchbook::itch
