#include <array>
#include <cstdint>

#include <catch2/catch_test_macros.hpp>

#include "itchbook/endian.hpp"

using namespace itchbook;

TEST_CASE("big-endian loads read the most significant byte first", "[endian]") {
  const std::array<std::uint8_t, 8> bytes{0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
  CHECK(load_be16(bytes.data()) == 0x0123);
  CHECK(load_be32(bytes.data()) == 0x01234567u);
  CHECK(load_be48(bytes.data()) == 0x0123456789ABull);
  CHECK(load_be64(bytes.data()) == 0x0123456789ABCDEFull);
}

TEST_CASE("stores round-trip through loads", "[endian]") {
  std::array<std::uint8_t, 8> bytes{};

  store_be16(bytes.data(), 0xBEEF);
  CHECK(bytes[0] == 0xBE);
  CHECK(load_be16(bytes.data()) == 0xBEEF);

  store_be32(bytes.data(), 0xDEADBEEFu);
  CHECK(bytes[0] == 0xDE);
  CHECK(load_be32(bytes.data()) == 0xDEADBEEFu);

  store_be48(bytes.data(), 0xFFEEDDCCBBAAull);
  CHECK(load_be48(bytes.data()) == 0xFFEEDDCCBBAAull);

  store_be64(bytes.data(), 0x0102030405060708ull);
  CHECK(bytes[7] == 0x08);
  CHECK(load_be64(bytes.data()) == 0x0102030405060708ull);
}

TEST_CASE("endian helpers are usable in constant expressions", "[endian]") {
  constexpr std::array<std::uint8_t, 4> bytes{0x00, 0x00, 0x01, 0x00};
  static_assert(load_be32(bytes.data()) == 256);
  SUCCEED();
}
