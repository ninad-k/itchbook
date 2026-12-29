#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "itchbook/book_builder.hpp"
#include "itchbook/generator.hpp"
#include "itchbook/itch_writer.hpp"
#include "itchbook/replay.hpp"

using namespace itchbook;

namespace {

constexpr std::uint16_t kLocate = 3;

itch::Header at(std::uint64_t ts) { return itch::Header{kLocate, 0, ts}; }

GeneratedFeed small_feed(std::uint64_t seed = 7) {
  GeneratorOptions options;
  options.symbols = 5;
  options.messages = 200'000;
  options.seed = seed;
  return generate_feed(options);
}

}  // namespace

TEST_CASE("the book builder follows a hand-written order lifecycle", "[builder]") {
  std::vector<std::uint8_t> bytes;
  itch::Writer writer(bytes);
  const Symbol stock = make_symbol("TEST");

  writer.stock_directory(at(1), stock);
  writer.add_order(at(2), 1, Side::Buy, 500, stock, 1'000'000);
  writer.add_order(at(3), 2, Side::Buy, 300, stock, 1'000'000);
  writer.add_order(at(4), 3, Side::Sell, 400, stock, 1'000'200);
  writer.order_executed(at(5), 1, 200, 1);                             // 1: 500 -> 300
  writer.order_cancel(at(6), 2, 100);                                  // 2: 300 -> 200
  writer.order_replace(at(7), 3, 4, 250, 1'000'100);                   // ask moves down
  writer.order_executed_with_price(at(8), 4, 50, 2, true, 1'000'050);  // 4: 250 -> 200
  writer.order_delete(at(9), 2);
  writer.trade(at(10), 0, Side::Buy, 75, stock, 1'000'050, 3);  // hidden, no book change

  BookBuilder builder;
  std::vector<TradePrint> prints;
  builder.set_trade_callback([&prints](const TradePrint& p) { prints.push_back(p); });
  const ReplayResult result = replay(bytes, builder);
  REQUIRE(result.ok());
  CHECK(result.messages == 10);

  const OrderBook* book = builder.book("TEST");
  REQUIRE(book != nullptr);
  CHECK(builder.book(kLocate) == book);
  CHECK(builder.locate_of("TEST") == kLocate);
  CHECK(builder.book("NOPE") == nullptr);

  REQUIRE(book->best(Side::Buy));
  CHECK(*book->best(Side::Buy) == LevelView{1'000'000, 300, 1});
  REQUIRE(book->best(Side::Sell));
  CHECK(*book->best(Side::Sell) == LevelView{1'000'100, 200, 1});
  CHECK(book->find(3) == nullptr);
  CHECK(book->order_count() == 2);

  const BookBuilder::Counters& c = builder.counters();
  CHECK(c.events == 10);
  CHECK(c.adds == 3);
  CHECK(c.executions == 2);
  CHECK(c.cancels == 1);
  CHECK(c.replaces == 1);
  CHECK(c.deletes == 1);
  CHECK(c.trades == 1);
  CHECK(c.executed_shares == 250);
  CHECK(c.rejected == 0);
  CHECK(builder.last_exchange_ts_ns() == 10);

  REQUIRE(prints.size() == 3);
  CHECK(prints[0].price == 1'000'000);  // executed at the resting price
  CHECK(prints[0].qty == 200);
  CHECK(prints[0].resting_side == Side::Buy);
  CHECK(prints[0].displayed);
  CHECK(prints[1].price == 1'000'050);  // execution with its own price
  CHECK(prints[1].resting_side == Side::Sell);
  CHECK_FALSE(prints[2].displayed);
}

TEST_CASE("events for unknown orders are counted, not applied", "[builder]") {
  std::vector<std::uint8_t> bytes;
  itch::Writer writer(bytes);
  const Symbol stock = make_symbol("TEST");
  writer.add_order(at(1), 1, Side::Buy, 100, stock, 1'000'000);  // defines the book: no directory
  writer.order_delete(at(2), 999);
  writer.order_executed(at(3), 999, 10, 1);
  writer.add_order(at(4), 1, Side::Buy, 100, stock, 1'000'000);  // duplicate id

  BookBuilder builder;
  REQUIRE(replay(bytes, builder).ok());
  CHECK(builder.counters().rejected == 3);
  REQUIRE(builder.book("TEST") != nullptr);
  CHECK(builder.book("TEST")->order_count() == 1);
}

TEST_CASE("a replay reproduces the generator's books exactly", "[replay]") {
  const GeneratedFeed feed = small_feed();
  REQUIRE(feed.messages > 200'000);

  BookBuilder builder;
  const ReplayResult result = replay(feed.data, builder);
  REQUIRE(result.ok());
  CHECK(result.messages == feed.messages);
  CHECK(result.bytes == feed.data.size());
  CHECK(builder.counters().rejected == 0);
  CHECK(builder.book_count() == 5);
  CHECK(builder.digest() == feed.digest);
  CHECK(result.latency_ns.count() > 0);

  for (const std::string& symbol : feed.symbols) {
    const OrderBook* book = builder.book(symbol);
    REQUIRE(book != nullptr);
    CHECK(book->order_count() > 0);
    CHECK_FALSE(book->crossed());
  }
}

TEST_CASE("the threaded pipeline builds the same books as the inline one", "[replay][threads]") {
  const GeneratedFeed feed = small_feed(99);

  ReplayOptions options;
  options.threaded = true;
  options.queue_capacity = 256;  // small, so the feed thread hits a full queue
  BookBuilder builder;
  const ReplayResult result = replay(feed.data, builder, options);

  REQUIRE(result.ok());
  CHECK(result.messages == feed.messages);
  CHECK(builder.counters().events == feed.messages);
  CHECK(builder.counters().rejected == 0);
  CHECK(builder.digest() == feed.digest);
  CHECK(result.latency_ns.count() > 0);
}

TEST_CASE("the generator is deterministic and seed-sensitive", "[generator]") {
  GeneratorOptions options;
  options.symbols = 3;
  options.messages = 20'000;
  options.seed = 1;
  const GeneratedFeed a = generate_feed(options);
  const GeneratedFeed b = generate_feed(options);
  CHECK(a.data == b.data);
  CHECK(a.digest == b.digest);

  options.seed = 2;
  const GeneratedFeed c = generate_feed(options);
  CHECK(a.data != c.data);
}

TEST_CASE("a symbol subscription builds only the requested books", "[replay]") {
  const GeneratedFeed feed = small_feed();

  BookBuilder everything;
  REQUIRE(replay(feed.data, everything).ok());

  BookBuilder filtered;
  filtered.subscribe("SYM002");
  REQUIRE(replay(feed.data, filtered).ok());

  CHECK(filtered.book_count() == 1);
  CHECK(filtered.book("SYM000") == nullptr);
  CHECK(filtered.counters().filtered > 0);
  CHECK(filtered.counters().rejected == 0);
  REQUIRE(filtered.book("SYM002") != nullptr);
  CHECK(filtered.book("SYM002")->digest() == everything.book("SYM002")->digest());
}

TEST_CASE("a truncated capture is replayed up to the cut and flagged", "[replay]") {
  GeneratedFeed feed = small_feed();
  feed.data.resize(feed.data.size() - 7);

  BookBuilder builder;
  const ReplayResult result = replay(feed.data, builder);
  CHECK_FALSE(result.ok());
  CHECK(result.truncated);
  CHECK(result.messages == feed.messages - 1);
}

TEST_CASE("the stepwise replayer reaches the same state as a full replay", "[replay]") {
  const GeneratedFeed feed = small_feed();

  Replayer replayer(feed.data);
  CHECK(replayer.advance(1'000) == 1'000);
  CHECK(replayer.messages() == 1'000);
  CHECK_FALSE(replayer.done());

  // Advance to a timestamp part-way through, then to the end.
  const std::uint64_t midpoint = replayer.builder().last_exchange_ts_ns() + 50'000'000;
  CHECK(replayer.advance_until(midpoint) > 0);
  CHECK(replayer.builder().last_exchange_ts_ns() >= midpoint);
  CHECK_FALSE(replayer.done());

  while (replayer.advance(10'000) != 0) {
  }
  CHECK(replayer.done());
  CHECK(replayer.status() == itch::ParseStatus::Ok);
  CHECK_FALSE(replayer.truncated());
  CHECK(replayer.messages() == feed.messages);
  CHECK(replayer.builder().digest() == feed.digest);
}

TEST_CASE("captures replay from a memory-mapped file", "[replay][file]") {
  const GeneratedFeed feed = small_feed();
  const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "itchbook_test_capture.itch";
  {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(feed.data.data()),
               static_cast<std::streamsize>(feed.data.size()));
    REQUIRE(file.good());
  }

  {
    BookBuilder builder;
    const ReplayResult result = replay_file(path, builder);
    CHECK(result.ok());
    CHECK(result.messages == feed.messages);
    CHECK(builder.digest() == feed.digest);

    Replayer replayer(path);
    while (replayer.advance(50'000) != 0) {
    }
    CHECK(replayer.builder().digest() == feed.digest);
  }
  std::filesystem::remove(path);

  BookBuilder builder;
  CHECK_THROWS_AS(replay_file(path, builder), std::system_error);
}

TEST_CASE("an empty file maps to an empty capture", "[replay][file]") {
  const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "itchbook_test_empty.itch";
  {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
  }
  {
    const MappedFile file(path);
    CHECK(file.empty());
    CHECK(file.bytes().empty());
  }
  std::filesystem::remove(path);
}

TEST_CASE("a paced replay holds its target rate and builds the same books", "[replay][threads]") {
  GeneratorOptions generator;
  generator.symbols = 2;
  generator.messages = 20'000;
  const GeneratedFeed feed = generate_feed(generator);

  for (const bool threaded : {false, true}) {
    ReplayOptions options;
    options.threaded = threaded;
    options.messages_per_second = 200'000.0;  // about 0.1 s for this feed
    options.latency_sample_every = 1;
    BookBuilder builder;
    const ReplayResult result = replay(feed.data, builder, options);

    REQUIRE(result.ok());
    CHECK(builder.digest() == feed.digest);
    CHECK(result.latency_ns.count() == feed.messages);
    // Pacing can only slow a replay down, so the achieved rate is bounded above.
    CHECK(result.messages_per_second() <= 200'000.0 * 1.05);
    CHECK(result.seconds >= 0.09);
  }
}
