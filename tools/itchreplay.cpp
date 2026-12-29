// itchreplay: replays an ITCH 5.0 capture and prints throughput, latency and
// the resulting top of book.
#include <array>
#include <cstdio>
#include <exception>

#include "cli.hpp"
#include "itchbook/book_builder.hpp"
#include "itchbook/replay.hpp"

namespace {

void print_book(const itchbook::BookBuilder& builder, const std::string& symbol,
                std::size_t depth) {
  const itchbook::OrderBook* book = builder.book(symbol);
  if (book == nullptr) {
    std::printf("\n%s: no book\n", symbol.c_str());
    return;
  }
  std::vector<itchbook::LevelView> bids(depth);
  std::vector<itchbook::LevelView> asks(depth);
  const std::size_t bid_count = book->depth(itchbook::Side::Buy, bids);
  const std::size_t ask_count = book->depth(itchbook::Side::Sell, asks);

  std::printf("\n%s  (%zu orders, %zu bid levels, %zu ask levels)\n", symbol.c_str(),
              book->order_count(), book->level_count(itchbook::Side::Buy),
              book->level_count(itchbook::Side::Sell));
  std::printf("  %10s %10s | %-10s %-10s\n", "bid qty", "bid", "ask", "ask qty");
  for (std::size_t i = 0; i < depth; ++i) {
    char left[32] = "";
    char right[32] = "";
    if (i < bid_count) {
      std::snprintf(left, sizeof(left), "%10llu %10.4f",
                    static_cast<unsigned long long>(bids[i].qty),
                    itchbook::to_double(bids[i].price));
    }
    if (i < ask_count) {
      std::snprintf(right, sizeof(right), "%-10.4f %-10llu", itchbook::to_double(asks[i].price),
                    static_cast<unsigned long long>(asks[i].qty));
    }
    if (i >= bid_count && i >= ask_count) {
      break;
    }
    std::printf("  %21s | %s\n", left, right);
  }
}

}  // namespace

int main(int argc, char** argv) {
  cli::Args args(argc, argv);
  if (args.flag("--help") || args.flag("-h")) {
    std::puts(
        "usage: itchreplay FILE [--threaded] [--symbol SYM]... [--depth N] [--sample N]\n"
        "\n"
        "Replays a NASDAQ ITCH 5.0 capture (BinaryFILE framing) and rebuilds the books.\n"
        "  --threaded     decode on one thread, build books on another\n"
        "  --symbol SYM   build and print only this symbol (repeatable)\n"
        "  --depth N      price levels to print per side (default 5)\n"
        "  --sample N     measure latency on every Nth message, 0 = off (default 64)\n"
        "  --rate N       pace the replay at N messages per second (default: unthrottled)");
    return 0;
  }

  itchbook::ReplayOptions options;
  options.threaded = args.flag("--threaded");
  options.latency_sample_every = static_cast<std::uint32_t>(args.number("--sample", 64));
  options.messages_per_second = static_cast<double>(args.number("--rate", 0));
  const std::size_t depth = static_cast<std::size_t>(args.number("--depth", 5));
  const std::vector<std::string> symbols = args.values("--symbol");
  const std::vector<std::string> files = args.positional();
  if (files.size() != 1) {
    std::fputs("error: expected exactly one capture file (see --help)\n", stderr);
    return 2;
  }

  itchbook::BookBuilder builder;
  for (const std::string& symbol : symbols) {
    builder.subscribe(symbol);
  }

  itchbook::ReplayResult result;
  try {
    result = itchbook::replay_file(files.front(), builder, options);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "error: %s: %s\n", files.front().c_str(), error.what());
    return 1;
  }

  const itchbook::BookBuilder::Counters& c = builder.counters();
  std::printf(
      "%s pipeline: %llu messages, %.1f MB in %.3f s  ->  %.2f M msg/s\n",
      options.threaded ? "threaded" : "inline", static_cast<unsigned long long>(result.messages),
      static_cast<double>(result.bytes) / 1e6, result.seconds, result.messages_per_second() / 1e6);
  cli::print_latency("decode-to-book latency", result.latency_ns);
  std::printf(
      "  adds %llu  executions %llu  cancels %llu  deletes %llu  replaces %llu  "
      "hidden trades %llu\n",
      static_cast<unsigned long long>(c.adds), static_cast<unsigned long long>(c.executions),
      static_cast<unsigned long long>(c.cancels), static_cast<unsigned long long>(c.deletes),
      static_cast<unsigned long long>(c.replaces), static_cast<unsigned long long>(c.trades));
  std::printf("  books %zu  filtered %llu  rejected %llu  digest %016llx\n", builder.book_count(),
              static_cast<unsigned long long>(c.filtered),
              static_cast<unsigned long long>(c.rejected),
              static_cast<unsigned long long>(builder.digest()));

  if (!result.ok()) {
    std::fprintf(stderr, "warning: capture is %s after %llu messages (offset %llu)\n",
                 result.truncated ? "truncated" : "malformed",
                 static_cast<unsigned long long>(result.messages),
                 static_cast<unsigned long long>(result.bytes));
  }

  std::vector<std::string> to_print = symbols;
  if (to_print.empty()) {
    to_print = builder.symbols();
    if (to_print.size() > 3) {
      to_print.resize(3);
    }
  }
  for (const std::string& symbol : to_print) {
    print_book(builder, symbol, depth);
  }
  return result.ok() ? 0 : 1;
}
