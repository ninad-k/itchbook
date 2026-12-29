#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "itchbook/matching_engine.hpp"

using namespace itchbook;

namespace {

struct Harness {
  MatchingEngine engine;
  std::vector<Fill> fills;

  Harness() {
    engine.set_fill_callback([this](const Fill& fill) { fills.push_back(fill); });
  }
};

}  // namespace

TEST_CASE("a passive order rests without trading", "[matching]") {
  Harness h;
  const SubmitResult result = h.engine.submit_limit(1, Side::Buy, 1'000'000, 500);
  CHECK(result.accepted);
  CHECK(result.filled == 0);
  CHECK(result.resting == 500);
  CHECK(h.fills.empty());
  REQUIRE(h.engine.book().best(Side::Buy));
  CHECK(h.engine.book().best(Side::Buy)->price == 1'000'000);
}

TEST_CASE("an aggressive order trades at the resting price", "[matching]") {
  Harness h;
  h.engine.submit_limit(1, Side::Sell, 1'000'100, 300);

  // Willing to pay 1'000'500 but gets the better resting price.
  const SubmitResult result = h.engine.submit_limit(2, Side::Buy, 1'000'500, 200);
  CHECK(result.filled == 200);
  CHECK(result.resting == 0);
  REQUIRE(h.fills.size() == 1);
  CHECK(h.fills[0].resting_id == 1);
  CHECK(h.fills[0].aggressor_id == 2);
  CHECK(h.fills[0].aggressor_side == Side::Buy);
  CHECK(h.fills[0].price == 1'000'100);
  CHECK(h.fills[0].qty == 200);
  CHECK(h.engine.book().find(1)->qty == 100);
  CHECK(h.engine.book().find(2) == nullptr);
}

TEST_CASE("matching honours price priority, then time priority", "[matching]") {
  Harness h;
  h.engine.submit_limit(1, Side::Sell, 1'000'200, 100);  // worse price
  h.engine.submit_limit(2, Side::Sell, 1'000'100, 100);  // best price, first
  h.engine.submit_limit(3, Side::Sell, 1'000'100, 100);  // best price, second

  const SubmitResult result = h.engine.submit_limit(4, Side::Buy, 1'000'200, 250);
  CHECK(result.filled == 250);
  REQUIRE(h.fills.size() == 3);
  CHECK(h.fills[0].resting_id == 2);
  CHECK(h.fills[1].resting_id == 3);
  CHECK(h.fills[2].resting_id == 1);
  CHECK(h.fills[2].qty == 50);
  CHECK(h.fills[2].price == 1'000'200);
  CHECK(h.engine.book().find(1)->qty == 50);
}

TEST_CASE("the remainder of a partially filled limit order rests", "[matching]") {
  Harness h;
  h.engine.submit_limit(1, Side::Buy, 999'900, 100);

  const SubmitResult result = h.engine.submit_limit(2, Side::Sell, 999'900, 400);
  CHECK(result.filled == 100);
  CHECK(result.resting == 300);
  CHECK(h.engine.book().best(Side::Buy) == std::nullopt);
  REQUIRE(h.engine.book().best(Side::Sell));
  CHECK(h.engine.book().best(Side::Sell)->qty == 300);
  CHECK_FALSE(h.engine.book().crossed());
}

TEST_CASE("a limit order stops at its limit", "[matching]") {
  Harness h;
  h.engine.submit_limit(1, Side::Sell, 1'000'100, 100);
  h.engine.submit_limit(2, Side::Sell, 1'000'300, 100);

  const SubmitResult result = h.engine.submit_limit(3, Side::Buy, 1'000'200, 200);
  CHECK(result.filled == 100);
  CHECK(result.resting == 100);
  CHECK(h.engine.book().find(2)->qty == 100);
  CHECK_FALSE(h.engine.book().crossed());
}

TEST_CASE("market orders sweep levels and never rest", "[matching]") {
  Harness h;
  h.engine.submit_limit(1, Side::Buy, 1'000'000, 100);
  h.engine.submit_limit(2, Side::Buy, 999'900, 100);

  const SubmitResult result = h.engine.submit_market(3, Side::Sell, 500);
  CHECK(result.accepted);
  CHECK(result.filled == 200);
  CHECK(result.resting == 0);
  REQUIRE(h.fills.size() == 2);
  CHECK(h.fills[0].price == 1'000'000);
  CHECK(h.fills[1].price == 999'900);
  CHECK(h.engine.book().empty());

  const SubmitResult none = h.engine.submit_market(4, Side::Sell, 100);
  CHECK(none.accepted);
  CHECK(none.filled == 0);
}

TEST_CASE("invalid submissions are rejected", "[matching]") {
  Harness h;
  h.engine.submit_limit(1, Side::Buy, 1'000'000, 100);
  CHECK_FALSE(h.engine.submit_limit(1, Side::Buy, 1'000'000, 100).accepted);  // duplicate id
  CHECK_FALSE(h.engine.submit_limit(2, Side::Buy, 1'000'000, 0).accepted);    // zero quantity
  CHECK_FALSE(h.engine.submit_market(1, Side::Sell, 100).accepted);
  CHECK(h.engine.book().order_count() == 1);
}

TEST_CASE("cancel removes a resting order", "[matching]") {
  Harness h;
  h.engine.submit_limit(1, Side::Buy, 1'000'000, 100);
  CHECK(h.engine.cancel(1));
  CHECK_FALSE(h.engine.cancel(1));
  CHECK(h.engine.book().empty());
}

TEST_CASE("modify keeps priority only when reducing size in place", "[matching]") {
  Harness h;
  h.engine.submit_limit(1, Side::Sell, 1'000'100, 300);
  h.engine.submit_limit(2, Side::Sell, 1'000'100, 300);

  SECTION("size down keeps the front of the queue") {
    const SubmitResult result = h.engine.modify(1, 1'000'100, 100);
    CHECK(result.accepted);
    CHECK(result.resting == 100);
    h.engine.submit_market(9, Side::Buy, 100);
    REQUIRE(h.fills.size() == 1);
    CHECK(h.fills[0].resting_id == 1);
  }
  SECTION("size up goes to the back of the queue") {
    CHECK(h.engine.modify(1, 1'000'100, 500).accepted);
    h.engine.submit_market(9, Side::Buy, 100);
    REQUIRE(h.fills.size() == 1);
    CHECK(h.fills[0].resting_id == 2);
  }
  SECTION("a price change that crosses trades immediately") {
    h.engine.submit_limit(3, Side::Buy, 1'000'000, 200);
    const SubmitResult result = h.engine.modify(3, 1'000'100, 200);
    CHECK(result.accepted);
    CHECK(result.filled == 200);
    REQUIRE(h.fills.size() == 1);
    CHECK(h.fills[0].resting_id == 1);
    CHECK(h.fills[0].aggressor_id == 3);
  }
  SECTION("unknown orders and zero sizes are rejected") {
    CHECK_FALSE(h.engine.modify(42, 1'000'100, 100).accepted);
    CHECK_FALSE(h.engine.modify(1, 1'000'100, 0).accepted);
    CHECK(h.engine.book().find(1)->qty == 300);
  }
}
