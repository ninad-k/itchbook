#include "itchbook/order_book.hpp"

#include <algorithm>
#include <cassert>

namespace itchbook {

namespace {

/// True if a level priced `level_price` sorts before `price` in the side's
/// storage order, i.e. is a strictly worse price.
constexpr bool sorts_before(Side side, Price level_price, Price price) noexcept {
  return side == Side::Buy ? level_price < price : level_price > price;
}

/// How many levels from the top of the book to probe linearly before falling
/// back to a binary search. Most book activity happens within a few ticks of
/// the best price, and a short backward scan over contiguous memory beats a
/// branchy binary search there.
constexpr std::size_t kTopProbe = 8;

constexpr std::uint64_t kFnvOffset = 0xCBF2'9CE4'8422'2325ull;
constexpr std::uint64_t kFnvPrime = 0x0000'0100'0000'01B3ull;

constexpr std::uint64_t fnv_mix(std::uint64_t hash, std::uint64_t value) noexcept {
  for (int i = 0; i < 8; ++i) {
    hash ^= (value >> (i * 8)) & 0xFFu;
    hash *= kFnvPrime;
  }
  return hash;
}

}  // namespace

OrderBook::OrderBook(std::size_t expected_orders) : index_(expected_orders * 2) {
  pool_.reserve(expected_orders);
  levels_[0].reserve(256);
  levels_[1].reserve(256);
}

std::size_t OrderBook::level_slot(Side side, Price price) const noexcept {
  const Levels& levels = side_levels(side);
  const std::size_t n = levels.size();
  const std::size_t window = std::min(n, kTopProbe);

  for (std::size_t k = 0; k < window; ++k) {
    const std::size_t i = n - 1 - k;
    if (levels[i].price == price) {
      return i;
    }
    if (sorts_before(side, levels[i].price, price)) {
      return i + 1;
    }
  }

  // Everything probed so far is a better price than `price`; search the rest.
  std::size_t lo = 0;
  std::size_t hi = n - window;
  while (lo < hi) {
    const std::size_t mid = lo + (hi - lo) / 2;
    if (sorts_before(side, levels[mid].price, price)) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

std::uint32_t OrderBook::allocate() {
  if (free_head_ != kNil) {
    const std::uint32_t idx = free_head_;
    free_head_ = pool_[idx].next;
    return idx;
  }
  pool_.emplace_back();
  return static_cast<std::uint32_t>(pool_.size() - 1);
}

void OrderBook::release(std::uint32_t idx) noexcept {
  pool_[idx].next = free_head_;
  free_head_ = idx;
}

bool OrderBook::add(OrderId id, Side side, Price price, Qty qty) {
  if (qty == 0 || index_.find(id) != OrderIndexMap::kNotFound) {
    return false;
  }

  const std::uint32_t idx = allocate();
  index_.insert(id, idx);

  Levels& levels = side_levels(side);
  const std::size_t slot = level_slot(side, price);
  if (slot == levels.size() || levels[slot].price != price) {
    Level fresh;
    fresh.price = price;
    levels.insert(levels.begin() + static_cast<std::ptrdiff_t>(slot), fresh);
  }
  Level& level = levels[slot];

  Order& order = pool_[idx];
  order.id = id;
  order.price = price;
  order.qty = qty;
  order.side = side;
  order.prev = level.tail;
  order.next = kNil;

  if (level.tail != kNil) {
    pool_[level.tail].next = idx;
  } else {
    level.head = idx;
  }
  level.tail = idx;
  level.qty += qty;
  ++level.count;
  return true;
}

void OrderBook::unlink(std::uint32_t idx) noexcept {
  const Order& order = pool_[idx];
  Levels& levels = side_levels(order.side);
  const std::size_t slot = level_slot(order.side, order.price);
  assert(slot < levels.size() && levels[slot].price == order.price);
  Level& level = levels[slot];

  if (order.prev != kNil) {
    pool_[order.prev].next = order.next;
  } else {
    level.head = order.next;
  }
  if (order.next != kNil) {
    pool_[order.next].prev = order.prev;
  } else {
    level.tail = order.prev;
  }

  level.qty -= order.qty;
  if (--level.count == 0) {
    levels.erase(levels.begin() + static_cast<std::ptrdiff_t>(slot));
  }
}

bool OrderBook::reduce(OrderId id, Qty qty) {
  if (qty == 0) {
    return false;
  }
  const std::uint32_t idx = index_.find(id);
  if (idx == OrderIndexMap::kNotFound) {
    return false;
  }
  Order& order = pool_[idx];
  if (qty >= order.qty) {
    unlink(idx);
    index_.erase(id);
    release(idx);
    return true;
  }

  Levels& levels = side_levels(order.side);
  const std::size_t slot = level_slot(order.side, order.price);
  assert(slot < levels.size() && levels[slot].price == order.price);
  levels[slot].qty -= qty;
  order.qty -= qty;
  return true;
}

bool OrderBook::remove(OrderId id) {
  const std::uint32_t idx = index_.erase(id);
  if (idx == OrderIndexMap::kNotFound) {
    return false;
  }
  unlink(idx);
  release(idx);
  return true;
}

bool OrderBook::replace(OrderId old_id, OrderId new_id, Price price, Qty qty) {
  if (qty == 0) {
    return false;
  }
  const std::uint32_t idx = index_.find(old_id);
  if (idx == OrderIndexMap::kNotFound) {
    return false;
  }
  if (new_id != old_id && index_.find(new_id) != OrderIndexMap::kNotFound) {
    return false;
  }
  const Side side = pool_[idx].side;
  unlink(idx);
  index_.erase(old_id);
  release(idx);
  return add(new_id, side, price, qty);
}

const Order* OrderBook::find(OrderId id) const noexcept {
  const std::uint32_t idx = index_.find(id);
  return idx == OrderIndexMap::kNotFound ? nullptr : &pool_[idx];
}

std::optional<LevelView> OrderBook::best(Side side) const noexcept {
  const Levels& levels = side_levels(side);
  if (levels.empty()) {
    return std::nullopt;
  }
  const Level& top = levels.back();
  return LevelView{top.price, top.qty, top.count};
}

const Order* OrderBook::front(Side side) const noexcept {
  const Levels& levels = side_levels(side);
  return levels.empty() ? nullptr : &pool_[levels.back().head];
}

std::size_t OrderBook::depth(Side side, std::span<LevelView> out) const noexcept {
  const Levels& levels = side_levels(side);
  const std::size_t n = std::min(out.size(), levels.size());
  for (std::size_t i = 0; i < n; ++i) {
    const Level& level = levels[levels.size() - 1 - i];
    out[i] = LevelView{level.price, level.qty, level.count};
  }
  return n;
}

std::optional<LevelView> OrderBook::level(Side side, Price price) const noexcept {
  const Levels& levels = side_levels(side);
  const std::size_t slot = level_slot(side, price);
  if (slot == levels.size() || levels[slot].price != price) {
    return std::nullopt;
  }
  return LevelView{levels[slot].price, levels[slot].qty, levels[slot].count};
}

bool OrderBook::crossed() const noexcept {
  const Levels& bids = side_levels(Side::Buy);
  const Levels& asks = side_levels(Side::Sell);
  return !bids.empty() && !asks.empty() && bids.back().price >= asks.back().price;
}

std::uint64_t OrderBook::digest() const noexcept {
  std::uint64_t hash = kFnvOffset;
  for (const Levels& levels : levels_) {
    hash = fnv_mix(hash, levels.size());
    for (const Level& level : levels) {
      hash = fnv_mix(hash, level.price);
      hash = fnv_mix(hash, level.qty);
      hash = fnv_mix(hash, level.count);
    }
  }
  return hash;
}

void OrderBook::clear() noexcept {
  pool_.clear();
  free_head_ = kNil;
  levels_[0].clear();
  levels_[1].clear();
  index_.clear();
}

}  // namespace itchbook
