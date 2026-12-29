#include <cstdint>
#include <random>
#include <unordered_map>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "itchbook/flat_map.hpp"

using itchbook::OrderIndexMap;

TEST_CASE("insert, find and erase", "[flat_map]") {
  OrderIndexMap map;
  CHECK(map.empty());
  CHECK(map.find(7) == OrderIndexMap::kNotFound);

  CHECK(map.insert(7, 70));
  CHECK(map.insert(0, 1));  // key zero is a valid key
  CHECK_FALSE(map.insert(7, 71));
  CHECK(map.size() == 2);
  CHECK(map.find(7) == 70);
  CHECK(map.find(0) == 1);

  CHECK(map.erase(7) == 70);
  CHECK(map.erase(7) == OrderIndexMap::kNotFound);
  CHECK(map.find(7) == OrderIndexMap::kNotFound);
  CHECK(map.find(0) == 1);
  CHECK(map.size() == 1);
}

TEST_CASE("grows past its initial capacity", "[flat_map]") {
  OrderIndexMap map(16);
  const std::size_t initial = map.capacity();
  for (std::uint64_t key = 0; key < 10'000; ++key) {
    REQUIRE(map.insert(key, static_cast<std::uint32_t>(key * 3)));
  }
  CHECK(map.capacity() > initial);
  CHECK(map.size() == 10'000);
  for (std::uint64_t key = 0; key < 10'000; ++key) {
    REQUIRE(map.find(key) == key * 3);
  }
}

TEST_CASE("erasing keeps every other key reachable", "[flat_map]") {
  // Keys that collide heavily stress backward-shift deletion, including
  // probe sequences that wrap around the end of the table.
  OrderIndexMap map(64);
  std::vector<std::uint64_t> keys;
  for (std::uint64_t i = 0; i < 24; ++i) {
    keys.push_back(i << 58);  // all hash near each other under Fibonacci hashing
  }
  for (std::size_t i = 0; i < keys.size(); ++i) {
    REQUIRE(map.insert(keys[i], static_cast<std::uint32_t>(i)));
  }
  for (std::size_t removed = 0; removed < keys.size(); removed += 2) {
    REQUIRE(map.erase(keys[removed]) == removed);
    for (std::size_t i = 0; i < keys.size(); ++i) {
      const bool gone = i % 2 == 0 && i <= removed;
      REQUIRE(map.find(keys[i]) == (gone ? OrderIndexMap::kNotFound : i));
    }
  }
}

TEST_CASE("matches std::unordered_map under random operations", "[flat_map]") {
  OrderIndexMap map(16);
  std::unordered_map<std::uint64_t, std::uint32_t> reference;
  std::mt19937_64 rng(20240229);

  for (int step = 0; step < 200'000; ++step) {
    // A small key space forces frequent hits, misses, and re-insertions.
    const std::uint64_t key = rng() % 4'096;
    const auto value = static_cast<std::uint32_t>(rng() % 1'000'000);
    switch (rng() % 3) {
      case 0: {
        const bool inserted = reference.emplace(key, value).second;
        REQUIRE(map.insert(key, value) == inserted);
        break;
      }
      case 1: {
        const auto it = reference.find(key);
        const std::uint32_t expected =
            it == reference.end() ? OrderIndexMap::kNotFound : it->second;
        REQUIRE(map.erase(key) == expected);
        if (it != reference.end()) {
          reference.erase(it);
        }
        break;
      }
      default: {
        const auto it = reference.find(key);
        const std::uint32_t expected =
            it == reference.end() ? OrderIndexMap::kNotFound : it->second;
        REQUIRE(map.find(key) == expected);
        break;
      }
    }
    REQUIRE(map.size() == reference.size());
  }

  map.clear();
  CHECK(map.empty());
  CHECK(map.find(1) == OrderIndexMap::kNotFound);
}
