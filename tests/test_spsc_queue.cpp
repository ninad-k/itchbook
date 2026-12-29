#include <cstdint>
#include <memory>
#include <thread>

#include <catch2/catch_test_macros.hpp>

#include "itchbook/spsc_queue.hpp"

using itchbook::SpscQueue;

TEST_CASE("capacity rounds up to a power of two", "[spsc]") {
  CHECK(SpscQueue<int>(1).capacity() == 2);
  CHECK(SpscQueue<int>(8).capacity() == 8);
  CHECK(SpscQueue<int>(9).capacity() == 16);
  CHECK(SpscQueue<int>(1000).capacity() == 1024);
}

TEST_CASE("items come out in the order they went in", "[spsc]") {
  SpscQueue<int> queue(4);
  int out = 0;
  CHECK_FALSE(queue.try_pop(out));

  for (int i = 0; i < 4; ++i) {
    REQUIRE(queue.try_push(i));
  }
  CHECK_FALSE(queue.try_push(99));  // full
  CHECK(queue.size_approx() == 4);

  for (int i = 0; i < 4; ++i) {
    REQUIRE(queue.try_pop(out));
    CHECK(out == i);
  }
  CHECK_FALSE(queue.try_pop(out));
}

TEST_CASE("indices wrap correctly over many laps", "[spsc]") {
  SpscQueue<std::uint64_t> queue(4);
  std::uint64_t out = 0;
  for (std::uint64_t i = 0; i < 10'000; ++i) {
    REQUIRE(queue.try_push(i));
    REQUIRE(queue.try_push(i + 1'000'000));
    REQUIRE(queue.try_pop(out));
    REQUIRE(out == i);
    REQUIRE(queue.try_pop(out));
    REQUIRE(out == i + 1'000'000);
  }
}

TEST_CASE("consume drains in batches", "[spsc]") {
  SpscQueue<int> queue(16);
  for (int i = 0; i < 10; ++i) {
    REQUIRE(queue.try_push(i));
  }
  int expected = 0;
  auto check = [&expected](const int& value) { CHECK(value == expected++); };

  CHECK(queue.consume(check, 4) == 4);
  CHECK(queue.consume(check, 100) == 6);
  CHECK(queue.consume(check, 100) == 0);
  CHECK(expected == 10);
}

TEST_CASE("move-only types are supported", "[spsc]") {
  SpscQueue<std::unique_ptr<int>> queue(4);
  REQUIRE(queue.try_push(std::make_unique<int>(7)));
  std::unique_ptr<int> out;
  REQUIRE(queue.try_pop(out));
  REQUIRE(out != nullptr);
  CHECK(*out == 7);
}

TEST_CASE("one producer and one consumer exchange every item exactly once", "[spsc][threads]") {
  // A small queue forces constant full/empty transitions, which is where an
  // incorrect implementation loses or duplicates items.
  constexpr std::uint64_t kItems = 2'000'000;
  SpscQueue<std::uint64_t> queue(64);
  std::uint64_t received = 0;
  std::uint64_t sum = 0;
  bool in_order = true;

  std::thread consumer([&] {
    std::uint64_t value = 0;
    while (received < kItems) {
      if (queue.try_pop(value)) {
        in_order = in_order && value == received;
        sum += value;
        ++received;
      } else {
        std::this_thread::yield();
      }
    }
  });

  for (std::uint64_t i = 0; i < kItems; ++i) {
    while (!queue.try_push(i)) {
      std::this_thread::yield();
    }
  }
  consumer.join();

  CHECK(received == kItems);
  CHECK(in_order);
  CHECK(sum == kItems * (kItems - 1) / 2);
}
