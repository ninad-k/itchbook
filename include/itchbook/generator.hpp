// Deterministic synthetic ITCH 5.0 feed.
//
// Real ITCH captures are large and their redistribution is restricted, so
// tests and benchmarks run on a generated feed instead. The generator drives
// real order books to make sure every message it emits is valid: it never
// cancels an order that is not live, and it executes against the order that
// actually has priority at the best price. The same seed always produces the
// same bytes on every platform.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace itchbook {

struct GeneratorOptions {
  std::uint32_t symbols = 8;           ///< Number of instruments, 1 to 1000.
  std::uint64_t messages = 1'000'000;  ///< Order-flow messages, excluding the preamble.
  std::uint64_t seed = 42;
};

struct GeneratedFeed {
  std::vector<std::uint8_t> data;  ///< Framed ITCH 5.0 bytes.
  std::uint64_t messages = 0;      ///< Total messages in `data`, preamble included.
  std::uint64_t digest = 0;        ///< Expected BookBuilder::digest() after a full replay.
  std::vector<std::string> symbols;
};

GeneratedFeed generate_feed(const GeneratorOptions& options);

}  // namespace itchbook
