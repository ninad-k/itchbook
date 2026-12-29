#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <random>
#include <unordered_map>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "itchbook/order_book.hpp"

using namespace itchbook;

namespace {

std::vector<LevelView> levels(const OrderBook& book, Side side, std::size_t max = 64) {
  std::vector<LevelView> out(max);
  out.resize(book.depth(side, out));
  return out;
}

/// Deliberately naive book built on node-based standard containers. It shares
/// no code or layout with OrderBook, so agreement between the two is evidence
/// that both are right.
class ReferenceBook {
 public:
  bool add(OrderId id, Side side, Price price, Qty qty) {
    if (qty == 0 || orders_.count(id) != 0) {
      return false;
    }
    std::list<OrderId>& queue = side_of(side)[price];
    queue.push_back(id);
    orders_[id] = Entry{side, price, qty, std::prev(queue.end())};
    return true;
  }

  bool reduce(OrderId id, Qty qty) {
    const auto it = orders_.find(id);
    if (it == orders_.end()) {
      return false;
    }
    if (qty >= it->second.qty) {
      return remove(id);
    }
    it->second.qty -= qty;
    return true;
  }

  bool remove(OrderId id) {
    const auto it = orders_.find(id);
    if (it == orders_.end()) {
      return false;
    }
    auto& side = side_of(it->second.side);
    const auto level = side.find(it->second.price);
    level->second.erase(it->second.position);
    if (level->second.empty()) {
      side.erase(level);
    }
    orders_.erase(it);
    return true;
  }

  bool replace(OrderId old_id, OrderId new_id, Price price, Qty qty) {
    const auto it = orders_.find(old_id);
    if (it == orders_.end() || qty == 0 || (new_id != old_id && orders_.count(new_id) != 0)) {
      return false;
    }
    const Side side = it->second.side;
    remove(old_id);
    return add(new_id, side, price, qty);
  }

  bool contains(OrderId id) const { return orders_.count(id) != 0; }
  Qty qty_of(OrderId id) const { return orders_.at(id).qty; }
  std::size_t order_count() const { return orders_.size(); }

  /// Levels best-first: highest bid first, lowest ask first.
  std::vector<LevelView> levels(Side side) const {
    std::vector<LevelView> out;
    const auto view = [this](Price price, const std::list<OrderId>& queue) {
      LevelView v{price, 0, static_cast<std::uint32_t>(queue.size())};
      for (const OrderId id : queue) {
        v.qty += orders_.at(id).qty;
      }
      return v;
    };
    if (side == Side::Buy) {
      for (auto it = bids_.rbegin(); it != bids_.rend(); ++it) {
        out.push_back(view(it->first, it->second));
      }
    } else {
      for (const auto& [price, queue] : asks_) {
        out.push_back(view(price, queue));
      }
    }
    return out;
  }

  /// The order with priority on a side, or 0 if the side is empty.
  OrderId front(Side side) const {
    if (side == Side::Buy) {
      return bids_.empty() ? 0 : bids_.rbegin()->second.front();
    }
    return asks_.empty() ? 0 : asks_.begin()->second.front();
  }

 private:
  struct Entry {
    Side side;
    Price price;
    Qty qty;
    std::list<OrderId>::iterator position;
  };

  std::map<Price, std::list<OrderId>>& side_of(Side side) {
    return side == Side::Buy ? bids_ : asks_;
  }

  std::map<Price, std::list<OrderId>> bids_;
  std::map<Price, std::list<OrderId>> asks_;
  std::unordered_map<OrderId, Entry> orders_;
};

}  // namespace

TEST_CASE("an empty book has no best prices", "[order_book]") {
  const OrderBook book;
  CHECK(book.empty());
  CHECK(book.order_count() == 0);
  CHECK(book.best(Side::Buy) == std::nullopt);
  CHECK(book.best(Side::Sell) == std::nullopt);
  CHECK(book.front(Side::Buy) == nullptr);
  CHECK(book.find(1) == nullptr);
  CHECK_FALSE(book.crossed());
}

TEST_CASE("orders aggregate into price levels", "[order_book]") {
  OrderBook book;
  REQUIRE(book.add(1, Side::Buy, 1'000'000, 100));
  REQUIRE(book.add(2, Side::Buy, 1'000'000, 250));
  REQUIRE(book.add(3, Side::Buy, 999'900, 400));
  REQUIRE(book.add(4, Side::Sell, 1'000'200, 300));
  REQUIRE(book.add(5, Side::Sell, 1'000'100, 50));

  CHECK(book.order_count() == 5);
  CHECK(book.level_count(Side::Buy) == 2);
  CHECK(book.level_count(Side::Sell) == 2);

  CHECK(*book.best(Side::Buy) == LevelView{1'000'000, 350, 2});
  CHECK(*book.best(Side::Sell) == LevelView{1'000'100, 50, 1});
  CHECK(*book.level(Side::Buy, 999'900) == LevelView{999'900, 400, 1});
  CHECK(book.level(Side::Buy, 123) == std::nullopt);
  CHECK_FALSE(book.crossed());

  // Depth is reported best-first on both sides.
  CHECK(levels(book, Side::Buy) == std::vector<LevelView>{{1'000'000, 350, 2}, {999'900, 400, 1}});
  CHECK(levels(book, Side::Sell) ==
        std::vector<LevelView>{{1'000'100, 50, 1}, {1'000'200, 300, 1}});

  std::vector<LevelView> one(1);
  CHECK(book.depth(Side::Buy, one) == 1);
  CHECK(one[0].price == 1'000'000);
}

TEST_CASE("invalid adds are rejected", "[order_book]") {
  OrderBook book;
  REQUIRE(book.add(1, Side::Buy, 1'000'000, 100));
  CHECK_FALSE(book.add(1, Side::Sell, 1'000'100, 100));  // duplicate id
  CHECK_FALSE(book.add(2, Side::Buy, 1'000'000, 0));     // zero quantity
  CHECK(book.order_count() == 1);
  CHECK(book.level_count(Side::Sell) == 0);
}

TEST_CASE("time priority within a level is first in, first out", "[order_book]") {
  OrderBook book;
  book.add(10, Side::Sell, 1'000'100, 100);
  book.add(11, Side::Sell, 1'000'100, 100);
  book.add(12, Side::Sell, 1'000'100, 100);
  REQUIRE(book.front(Side::Sell)->id == 10);

  book.remove(10);
  REQUIRE(book.front(Side::Sell)->id == 11);

  // A partial reduce keeps the order's place in the queue.
  book.reduce(11, 40);
  REQUIRE(book.front(Side::Sell)->id == 11);
  CHECK(book.front(Side::Sell)->qty == 60);

  // Removing from the middle and the tail leaves the head alone.
  book.add(13, Side::Sell, 1'000'100, 100);
  book.remove(12);
  book.remove(13);
  REQUIRE(book.front(Side::Sell)->id == 11);
  CHECK(*book.best(Side::Sell) == LevelView{1'000'100, 60, 1});
}

TEST_CASE("reduce removes an order once its quantity is exhausted", "[order_book]") {
  OrderBook book;
  book.add(1, Side::Buy, 1'000'000, 100);
  book.add(2, Side::Buy, 999'900, 100);

  CHECK(book.reduce(1, 30));
  CHECK(book.find(1)->qty == 70);
  CHECK(book.reduce(1, 70));
  CHECK(book.find(1) == nullptr);
  CHECK(book.best(Side::Buy)->price == 999'900);  // the empty level is gone

  CHECK(book.reduce(2, 1'000));  // over-reduce removes
  CHECK(book.empty());
  CHECK_FALSE(book.reduce(2, 1));
  CHECK_FALSE(book.remove(2));
}

TEST_CASE("replace moves an order and gives up its priority", "[order_book]") {
  OrderBook book;
  book.add(1, Side::Buy, 1'000'000, 100);
  book.add(2, Side::Buy, 1'000'000, 100);

  REQUIRE(book.replace(1, 3, 1'000'000, 500));
  CHECK(book.find(1) == nullptr);
  REQUIRE(book.find(3) != nullptr);
  CHECK(book.find(3)->side == Side::Buy);
  CHECK(book.find(3)->qty == 500);
  CHECK(book.front(Side::Buy)->id == 2);  // 3 went to the back

  REQUIRE(book.replace(3, 4, 1'000'050, 200));
  CHECK(*book.best(Side::Buy) == LevelView{1'000'050, 200, 1});

  CHECK_FALSE(book.replace(99, 100, 1'000'000, 100));  // unknown original
  CHECK_FALSE(book.replace(4, 2, 1'000'000, 100));     // new id already live
  CHECK(book.find(4) != nullptr);                      // failed replace changes nothing
  CHECK(book.order_count() == 2);
}

TEST_CASE("crossed books are detected", "[order_book]") {
  OrderBook book;
  book.add(1, Side::Buy, 1'000'100, 100);
  book.add(2, Side::Sell, 1'000'100, 100);
  CHECK(book.crossed());
  book.remove(1);
  CHECK_FALSE(book.crossed());
}

TEST_CASE("the digest depends on state, not on history", "[order_book]") {
  OrderBook a;
  a.add(1, Side::Buy, 1'000'000, 100);
  a.add(2, Side::Sell, 1'000'100, 200);

  // Same aggregated state reached by a different route and different ids.
  OrderBook b;
  b.add(7, Side::Sell, 1'000'100, 500);
  b.add(8, Side::Buy, 999'000, 100);
  b.add(9, Side::Buy, 1'000'000, 100);
  b.reduce(7, 300);
  b.remove(8);
  CHECK(a.digest() == b.digest());

  b.reduce(9, 1);
  CHECK(a.digest() != b.digest());

  a.clear();
  CHECK(a.empty());
  CHECK(a.digest() == OrderBook().digest());
  CHECK(a.add(1, Side::Buy, 1'000'000, 100));  // usable after clear
}

TEST_CASE("slots are recycled across many add and remove cycles", "[order_book]") {
  OrderBook book(16);
  for (OrderId round = 0; round < 2'000; ++round) {
    for (OrderId i = 0; i < 50; ++i) {
      REQUIRE(book.add(round * 100 + i, i % 2 == 0 ? Side::Buy : Side::Sell,
                       static_cast<Price>(1'000'000 + (i % 2 == 0 ? -100 : 100) * (1 + i / 2)),
                       10));
    }
    for (OrderId i = 0; i < 50; ++i) {
      REQUIRE(book.remove(round * 100 + i));
    }
  }
  CHECK(book.empty());
  CHECK(book.level_count(Side::Buy) == 0);
  CHECK(book.level_count(Side::Sell) == 0);
}

TEST_CASE("matches a reference implementation under random operations", "[order_book]") {
  OrderBook book(64);
  ReferenceBook reference;
  std::mt19937_64 rng(0xC0FFEE);
  std::vector<OrderId> ids;  // may contain ids that are no longer live
  OrderId next_id = 1;

  const auto random_price = [&rng] {
    // 60 price points around the mid; sides overlap, so crossed states occur.
    return static_cast<Price>(1'000'000 + (static_cast<int>(rng() % 60) - 30) * 100);
  };
  const auto pick = [&]() -> OrderId {
    if (ids.empty() || rng() % 20 == 0) {
      return 1'000'000'000 + rng() % 100;  // an id that never existed
    }
    return ids[rng() % ids.size()];
  };

  for (int step = 0; step < 300'000; ++step) {
    const std::uint64_t roll = rng() % 100;
    if (roll < 45) {
      const OrderId id = rng() % 50 == 0 && !ids.empty() ? pick() : next_id++;
      const Side side = rng() % 2 == 0 ? Side::Buy : Side::Sell;
      const Price price = random_price();
      const Qty qty = static_cast<Qty>(rng() % 500);  // zero is possible and must be rejected
      const bool expected = reference.add(id, side, price, qty);
      REQUIRE(book.add(id, side, price, qty) == expected);
      if (expected) {
        ids.push_back(id);
      }
    } else if (roll < 65) {
      const OrderId id = pick();
      const Qty qty = static_cast<Qty>(1 + rng() % 300);
      REQUIRE(book.reduce(id, qty) == reference.reduce(id, qty));
    } else if (roll < 88) {
      const OrderId id = pick();
      REQUIRE(book.remove(id) == reference.remove(id));
    } else {
      const OrderId old_id = pick();
      const OrderId new_id = next_id++;
      const Price price = random_price();
      const Qty qty = static_cast<Qty>(1 + rng() % 500);
      const bool expected = reference.replace(old_id, new_id, price, qty);
      REQUIRE(book.replace(old_id, new_id, price, qty) == expected);
      if (expected) {
        ids.push_back(new_id);
      }
    }

    // Cheap invariants on every step.
    REQUIRE(book.order_count() == reference.order_count());
    for (const Side side : {Side::Buy, Side::Sell}) {
      const Order* front = book.front(side);
      REQUIRE((front == nullptr ? OrderId{0} : front->id) == reference.front(side));
    }

    // Full comparison periodically.
    if (step % 1'000 == 0) {
      for (const Side side : {Side::Buy, Side::Sell}) {
        REQUIRE(levels(book, side, 128) == reference.levels(side));
      }
      for (const OrderId id : ids) {
        const Order* order = book.find(id);
        REQUIRE((order != nullptr) == reference.contains(id));
        if (order != nullptr) {
          REQUIRE(order->qty == reference.qty_of(id));
        }
      }
      // Keep the id list from growing without bound.
      std::erase_if(ids, [&reference](OrderId id) { return !reference.contains(id); });
    }
  }
}
