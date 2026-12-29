// Fundamental value types shared by every component.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace itchbook {

using OrderId = std::uint64_t;

/// Fixed-point price with four implied decimal places, as used by ITCH 5.0.
/// 1'234'500 means 123.45.
using Price = std::uint32_t;
using Qty = std::uint32_t;

inline constexpr Price kPriceScale = 10'000;

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };

constexpr Side opposite(Side s) noexcept { return s == Side::Buy ? Side::Sell : Side::Buy; }

constexpr double to_double(Price p) noexcept {
  return static_cast<double>(p) / static_cast<double>(kPriceScale);
}

/// ITCH symbols are eight ASCII characters, left justified and space padded.
using Symbol = std::array<char, 8>;

constexpr Symbol make_symbol(std::string_view text) noexcept {
  Symbol s{' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
  for (std::size_t i = 0; i < s.size() && i < text.size(); ++i) {
    s[i] = text[i];
  }
  return s;
}

inline std::string to_string(const Symbol& s) {
  std::size_t len = s.size();
  while (len > 0 && s[len - 1] == ' ') {
    --len;
  }
  return std::string(s.data(), len);
}

}  // namespace itchbook
