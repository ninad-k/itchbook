#include <cstdint>
#include <span>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "itchbook/book_event.hpp"
#include "itchbook/itch.hpp"
#include "itchbook/itch_writer.hpp"

using namespace itchbook;

namespace {

/// Records every decoded message so tests can assert on it.
struct Recorder : itch::HandlerBase {
  std::vector<itch::SystemEvent> system_events;
  std::vector<itch::StockDirectory> directories;
  std::vector<itch::AddOrder> adds;
  std::vector<itch::OrderExecuted> executions;
  std::vector<itch::OrderExecutedWithPrice> priced_executions;
  std::vector<itch::OrderCancel> cancels;
  std::vector<itch::OrderDelete> deletes;
  std::vector<itch::OrderReplace> replaces;
  std::vector<itch::Trade> trades;
  std::vector<char> others;

  void on_system_event(const itch::SystemEvent& m) { system_events.push_back(m); }
  void on_stock_directory(const itch::StockDirectory& m) { directories.push_back(m); }
  void on_add_order(const itch::AddOrder& m) { adds.push_back(m); }
  void on_order_executed(const itch::OrderExecuted& m) { executions.push_back(m); }
  void on_order_executed_with_price(const itch::OrderExecutedWithPrice& m) {
    priced_executions.push_back(m);
  }
  void on_order_cancel(const itch::OrderCancel& m) { cancels.push_back(m); }
  void on_order_delete(const itch::OrderDelete& m) { deletes.push_back(m); }
  void on_order_replace(const itch::OrderReplace& m) { replaces.push_back(m); }
  void on_trade(const itch::Trade& m) { trades.push_back(m); }
  void on_other(char type, std::span<const std::uint8_t>) { others.push_back(type); }
};

constexpr itch::Header kHeader{42, 7, 34'200'123'456'789ull};

void check_header(const itch::Header& h) {
  CHECK(h.locate == 42);
  CHECK(h.tracking == 7);
  CHECK(h.timestamp_ns == 34'200'123'456'789ull);
}

}  // namespace

TEST_CASE("message sizes match the ITCH 5.0 specification", "[itch]") {
  CHECK(itch::message_size('S') == 12);
  CHECK(itch::message_size('R') == 39);
  CHECK(itch::message_size('A') == 36);
  CHECK(itch::message_size('F') == 40);
  CHECK(itch::message_size('E') == 31);
  CHECK(itch::message_size('C') == 36);
  CHECK(itch::message_size('X') == 23);
  CHECK(itch::message_size('D') == 19);
  CHECK(itch::message_size('U') == 35);
  CHECK(itch::message_size('P') == 44);
  CHECK(itch::message_size('Q') == 40);
  CHECK(itch::message_size('I') == 50);
  CHECK(itch::message_size('?') == 0);
}

TEST_CASE("every book-affecting message round-trips through the writer", "[itch]") {
  std::vector<std::uint8_t> bytes;
  itch::Writer writer(bytes);
  const Symbol stock = make_symbol("AAPL");

  writer.system_event(kHeader, 'Q');
  writer.stock_directory(kHeader, stock);
  writer.add_order(kHeader, 1001, Side::Buy, 300, stock, 1'502'500);
  writer.order_executed(kHeader, 1001, 100, 555);
  writer.order_executed_with_price(kHeader, 1001, 50, 556, false, 1'502'400);
  writer.order_cancel(kHeader, 1001, 25);
  writer.order_replace(kHeader, 1001, 1002, 400, 1'503'000);
  writer.order_delete(kHeader, 1002);
  writer.trade(kHeader, 0, Side::Sell, 75, stock, 1'502'700, 557);

  Recorder recorder;
  const itch::StreamResult result = itch::parse_stream(bytes, recorder);
  REQUIRE(result.ok());
  CHECK(result.messages == 9);
  CHECK(result.bytes_consumed == bytes.size());

  REQUIRE(recorder.system_events.size() == 1);
  check_header(recorder.system_events[0].header);
  CHECK(recorder.system_events[0].event_code == 'Q');

  REQUIRE(recorder.directories.size() == 1);
  check_header(recorder.directories[0].header);
  CHECK(recorder.directories[0].stock == stock);

  REQUIRE(recorder.adds.size() == 1);
  const itch::AddOrder& add = recorder.adds[0];
  check_header(add.header);
  CHECK(add.ref == 1001);
  CHECK(add.side == Side::Buy);
  CHECK(add.shares == 300);
  CHECK(add.stock == stock);
  CHECK(add.price == 1'502'500);
  CHECK_FALSE(add.has_mpid);

  REQUIRE(recorder.executions.size() == 1);
  CHECK(recorder.executions[0].ref == 1001);
  CHECK(recorder.executions[0].shares == 100);
  CHECK(recorder.executions[0].match == 555);

  REQUIRE(recorder.priced_executions.size() == 1);
  CHECK(recorder.priced_executions[0].shares == 50);
  CHECK(recorder.priced_executions[0].match == 556);
  CHECK_FALSE(recorder.priced_executions[0].printable);
  CHECK(recorder.priced_executions[0].price == 1'502'400);

  REQUIRE(recorder.cancels.size() == 1);
  CHECK(recorder.cancels[0].ref == 1001);
  CHECK(recorder.cancels[0].shares == 25);

  REQUIRE(recorder.replaces.size() == 1);
  CHECK(recorder.replaces[0].original_ref == 1001);
  CHECK(recorder.replaces[0].new_ref == 1002);
  CHECK(recorder.replaces[0].shares == 400);
  CHECK(recorder.replaces[0].price == 1'503'000);

  REQUIRE(recorder.deletes.size() == 1);
  CHECK(recorder.deletes[0].ref == 1002);

  REQUIRE(recorder.trades.size() == 1);
  CHECK(recorder.trades[0].side == Side::Sell);
  CHECK(recorder.trades[0].shares == 75);
  CHECK(recorder.trades[0].price == 1'502'700);
  CHECK(recorder.trades[0].match == 557);
}

TEST_CASE("a hand-assembled Add Order decodes field by field", "[itch]") {
  // Built byte by byte from the specification, independently of the writer.
  const std::vector<std::uint8_t> message{
      'A',                                             // type
      0x00, 0x2A,                                      // stock locate 42
      0x00, 0x07,                                      // tracking number 7
      0x00, 0x00, 0x00, 0x00, 0x03, 0xE8,              // timestamp 1000 ns
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x39,  // reference 12345
      'S',                                             // sell
      0x00, 0x00, 0x01, 0xF4,                          // 500 shares
      'M',  'S',  'F',  'T',  ' ',  ' ',  ' ',  ' ',   // stock
      0x00, 0x3D, 0x09, 0x00,                          // price 4'000'000 = 400.0000
  };
  REQUIRE(message.size() == 36);

  Recorder recorder;
  REQUIRE(itch::parse_message(message, recorder) == itch::ParseStatus::Ok);
  REQUIRE(recorder.adds.size() == 1);
  const itch::AddOrder& add = recorder.adds[0];
  CHECK(add.header.locate == 42);
  CHECK(add.header.tracking == 7);
  CHECK(add.header.timestamp_ns == 1000);
  CHECK(add.ref == 12345);
  CHECK(add.side == Side::Sell);
  CHECK(add.shares == 500);
  CHECK(to_string(add.stock) == "MSFT");
  CHECK(add.price == 4'000'000);
  CHECK(to_double(add.price) == 400.0);
}

TEST_CASE("attributed adds decode as adds", "[itch]") {
  std::vector<std::uint8_t> message(40, 0);
  message[0] = 'F';
  store_be64(message.data() + 11, 99);
  message[19] = 'B';
  store_be32(message.data() + 20, 10);
  store_be32(message.data() + 32, 123);

  Recorder recorder;
  REQUIRE(itch::parse_message(message, recorder) == itch::ParseStatus::Ok);
  REQUIRE(recorder.adds.size() == 1);
  CHECK(recorder.adds[0].ref == 99);
  CHECK(recorder.adds[0].has_mpid);
}

TEST_CASE("messages without a dedicated callback reach on_other", "[itch]") {
  std::vector<std::uint8_t> message(itch::message_size('H'), 0);
  message[0] = 'H';
  Recorder recorder;
  REQUIRE(itch::parse_message(message, recorder) == itch::ParseStatus::Ok);
  REQUIRE(recorder.others.size() == 1);
  CHECK(recorder.others[0] == 'H');
}

TEST_CASE("malformed messages are rejected", "[itch]") {
  Recorder recorder;

  SECTION("empty") { CHECK(itch::parse_message({}, recorder) == itch::ParseStatus::Empty); }
  SECTION("unknown type") {
    const std::vector<std::uint8_t> message(20, static_cast<std::uint8_t>('~'));
    CHECK(itch::parse_message(message, recorder) == itch::ParseStatus::UnknownType);
  }
  SECTION("wrong length for the type") {
    std::vector<std::uint8_t> message(35, 0);  // an Add Order is 36 bytes
    message[0] = 'A';
    CHECK(itch::parse_message(message, recorder) == itch::ParseStatus::BadLength);
    CHECK(recorder.adds.empty());
  }
}

TEST_CASE("stream parsing reports truncation and errors with an offset", "[itch]") {
  std::vector<std::uint8_t> bytes;
  itch::Writer writer(bytes);
  writer.order_delete(kHeader, 1);
  writer.order_delete(kHeader, 2);
  const std::size_t two_messages = bytes.size();
  writer.order_delete(kHeader, 3);

  SECTION("cut inside a message body") {
    bytes.resize(bytes.size() - 5);
    Recorder recorder;
    const itch::StreamResult result = itch::parse_stream(bytes, recorder);
    CHECK_FALSE(result.ok());
    CHECK(result.truncated);
    CHECK(result.messages == 2);
    CHECK(result.bytes_consumed == two_messages);
  }
  SECTION("cut inside a length prefix") {
    bytes.resize(two_messages + 1);
    Recorder recorder;
    const itch::StreamResult result = itch::parse_stream(bytes, recorder);
    CHECK(result.truncated);
    CHECK(result.messages == 2);
  }
  SECTION("an unknown type stops the stream") {
    bytes[two_messages + 2] = '~';
    Recorder recorder;
    const itch::StreamResult result = itch::parse_stream(bytes, recorder);
    CHECK(result.status == itch::ParseStatus::UnknownType);
    CHECK_FALSE(result.truncated);
    CHECK(result.messages == 2);
    CHECK(result.bytes_consumed == two_messages);
  }
  SECTION("an empty stream is fine") {
    Recorder recorder;
    const itch::StreamResult result = itch::parse_stream({}, recorder);
    CHECK(result.ok());
    CHECK(result.messages == 0);
  }
}

TEST_CASE("the event decoder maps ITCH messages to book events", "[itch]") {
  std::vector<std::uint8_t> bytes;
  itch::Writer writer(bytes);
  const Symbol stock = make_symbol("NVDA");
  writer.add_order(kHeader, 5, Side::Sell, 200, stock, 9'000'000);
  writer.order_replace(kHeader, 5, 6, 150, 9'000'100);
  writer.order_executed_with_price(kHeader, 6, 50, 1, true, 9'000'050);

  std::vector<BookEvent> events;
  auto sink = [&events](const BookEvent& e) { events.push_back(e); };
  itch::EventDecoder decoder(sink);
  decoder.recv_ticks = 77;
  REQUIRE(itch::parse_stream(bytes, decoder).ok());
  REQUIRE(events.size() == 3);

  CHECK(events[0].type == EventType::Add);
  CHECK(events[0].order_id == 5);
  CHECK(events[0].side == Side::Sell);
  CHECK(events[0].qty == 200);
  CHECK(events[0].price == 9'000'000);
  CHECK(events[0].symbol == stock);
  CHECK(events[0].locate == 42);
  CHECK(events[0].exchange_ts_ns == kHeader.timestamp_ns);
  CHECK(events[0].recv_ticks == 77);

  CHECK(events[1].type == EventType::Replace);
  CHECK(events[1].order_id == 5);
  CHECK(events[1].new_order_id == 6);
  CHECK(events[1].qty == 150);
  CHECK(events[1].price == 9'000'100);

  CHECK(events[2].type == EventType::ExecuteWithPrice);
  CHECK(events[2].order_id == 6);
  CHECK(events[2].price == 9'000'050);
  CHECK(events[2].code == 'Y');
}
