// Price-time priority limit order book for a single instrument.
//
// Layout choices, all aimed at keeping the hot path in cache:
//   * Orders live in one contiguous pool and are linked into per-price FIFO
//     queues by 32-bit indices, so an order is 32 bytes and no operation
//     allocates once the pool has warmed up.
//   * Price levels are kept in two sorted vectors with the best price at the
//     back. Activity clusters at the top of the book, so the common insert,
//     lookup and erase touch only the last few elements.
//   * Order ids resolve through a flat open-addressing table.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "itchbook/flat_map.hpp"
#include "itchbook/types.hpp"

namespace itchbook {

struct Order {
  OrderId id = 0;
  Price price = 0;
  Qty qty = 0;
  std::uint32_t prev = 0;  ///< Older neighbour in the level queue, or OrderBook::kNil.
  std::uint32_t next = 0;  ///< Newer neighbour in the level queue, or OrderBook::kNil.
  Side side = Side::Buy;
};

/// Aggregated view of one price level.
struct LevelView {
  Price price = 0;
  std::uint64_t qty = 0;
  std::uint32_t orders = 0;

  friend bool operator==(const LevelView&, const LevelView&) = default;
};

class OrderBook {
 public:
  static constexpr std::uint32_t kNil = 0xFFFF'FFFFu;

  explicit OrderBook(std::size_t expected_orders = 1024);

  /// Adds a resting order at the back of its price level's queue.
  /// Fails if the id is already live or the quantity is zero.
  bool add(OrderId id, Side side, Price price, Qty qty);

  /// Reduces an order's open quantity, keeping its queue position. Removes the
  /// order when the reduction reaches its remaining quantity. Used for both
  /// partial cancels and executions. Fails if the id is unknown or qty is zero.
  bool reduce(OrderId id, Qty qty);

  /// Removes an order entirely. Fails if the id is unknown.
  bool remove(OrderId id);

  /// Cancels old_id and enters new_id on the same side with a new price and
  /// quantity, at the back of the queue. Fails without changing the book if
  /// old_id is unknown, new_id is already live, or qty is zero.
  bool replace(OrderId old_id, OrderId new_id, Price price, Qty qty);

  [[nodiscard]] const Order* find(OrderId id) const noexcept;

  /// Best (highest bid or lowest ask) level, if the side is not empty.
  [[nodiscard]] std::optional<LevelView> best(Side side) const noexcept;

  /// The order with time priority at the best level, if any.
  [[nodiscard]] const Order* front(Side side) const noexcept;

  /// Copies up to out.size() levels, best first. Returns how many were written.
  std::size_t depth(Side side, std::span<LevelView> out) const noexcept;

  /// Aggregated view of one price, if any order rests there.
  [[nodiscard]] std::optional<LevelView> level(Side side, Price price) const noexcept;

  [[nodiscard]] std::size_t order_count() const noexcept { return index_.size(); }
  [[nodiscard]] std::size_t level_count(Side side) const noexcept {
    return levels_[static_cast<std::size_t>(side)].size();
  }
  [[nodiscard]] bool empty() const noexcept { return index_.empty(); }

  /// True if the best bid is at or above the best ask.
  [[nodiscard]] bool crossed() const noexcept;

  /// Deterministic hash of every level on both sides. Two books with the same
  /// aggregated state have the same digest regardless of how they got there.
  [[nodiscard]] std::uint64_t digest() const noexcept;

  void clear() noexcept;

 private:
  struct Level {
    Price price = 0;
    std::uint32_t count = 0;
    std::uint64_t qty = 0;
    std::uint32_t head = kNil;  ///< Oldest order.
    std::uint32_t tail = kNil;  ///< Newest order.
  };

  using Levels = std::vector<Level>;

  [[nodiscard]] Levels& side_levels(Side side) noexcept {
    return levels_[static_cast<std::size_t>(side)];
  }
  [[nodiscard]] const Levels& side_levels(Side side) const noexcept {
    return levels_[static_cast<std::size_t>(side)];
  }

  /// Index of the level holding `price`, or of the slot where it would be
  /// inserted. Bids are sorted ascending and asks descending, so the best
  /// price of either side is at the back.
  [[nodiscard]] std::size_t level_slot(Side side, Price price) const noexcept;

  std::uint32_t allocate();
  void release(std::uint32_t idx) noexcept;
  void unlink(std::uint32_t idx) noexcept;

  std::vector<Order> pool_;
  std::uint32_t free_head_ = kNil;
  Levels levels_[2];
  OrderIndexMap index_;
};

}  // namespace itchbook
