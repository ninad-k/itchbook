// Python bindings. The module is deliberately small: generate or open a
// capture, step a replay forward, inspect the books between steps, and
// simulate executions with the matching engine.
#include <cstdint>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <pybind11/functional.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include "itchbook/book_builder.hpp"
#include "itchbook/generator.hpp"
#include "itchbook/matching_engine.hpp"
#include "itchbook/replay.hpp"

namespace py = pybind11;
using namespace itchbook;

namespace {

Side parse_side(const std::string& side) {
  if (side == "buy" || side == "bid" || side == "B") {
    return Side::Buy;
  }
  if (side == "sell" || side == "ask" || side == "S") {
    return Side::Sell;
  }
  throw py::value_error("side must be 'buy' or 'sell'");
}

const char* side_name(Side side) { return side == Side::Buy ? "buy" : "sell"; }

Price to_price(double price) {
  if (price < 0.0 || price > 429'496.0) {
    throw py::value_error("price out of range");
  }
  return static_cast<Price>(price * kPriceScale + 0.5);
}

/// A trade print with the locate code already resolved to a symbol.
struct PyTrade {
  std::uint64_t timestamp_ns;
  std::string symbol;
  double price;
  Qty qty;
  Side resting_side;
  bool displayed;
};

/// Owns the capture bytes (when built from a Python buffer) and the replay
/// state that points into them.
class PyReplayer {
 public:
  explicit PyReplayer(const std::string& path) : replayer_(std::make_unique<Replayer>(path)) {}

  explicit PyReplayer(std::vector<std::uint8_t> data)
      : owned_(std::move(data)), replayer_(std::make_unique<Replayer>(owned_)) {}

  Replayer& get() { return *replayer_; }

  const OrderBook& book(const std::string& symbol) {
    const OrderBook* book = replayer_->builder().book(symbol);
    if (book == nullptr) {
      throw py::key_error("no book for symbol '" + symbol + "'");
    }
    return *book;
  }

 private:
  std::vector<std::uint8_t> owned_;
  std::unique_ptr<Replayer> replayer_;
};

std::vector<LevelView> depth(const OrderBook& book, Side side, std::size_t levels) {
  std::vector<LevelView> out(levels);
  out.resize(book.depth(side, out));
  return out;
}

}  // namespace

PYBIND11_MODULE(itchbook, m) {
  m.doc() = "Limit order book and NASDAQ ITCH 5.0 market-data replay engine";
  m.attr("PRICE_SCALE") = kPriceScale;

  py::class_<LevelView>(m, "Level", "One aggregated price level.")
      .def_property_readonly("price", [](const LevelView& l) { return to_double(l.price); })
      .def_readonly("price_raw", &LevelView::price, "Price in units of 1/10000.")
      .def_readonly("qty", &LevelView::qty)
      .def_readonly("orders", &LevelView::orders)
      .def("__repr__", [](const LevelView& l) {
        return "Level(price=" + std::to_string(to_double(l.price)) +
               ", qty=" + std::to_string(l.qty) + ", orders=" + std::to_string(l.orders) + ")";
      });

  py::class_<PyTrade>(m, "Trade", "One execution reported by the feed.")
      .def_readonly("timestamp_ns", &PyTrade::timestamp_ns)
      .def_readonly("symbol", &PyTrade::symbol)
      .def_readonly("price", &PyTrade::price)
      .def_readonly("qty", &PyTrade::qty)
      .def_property_readonly("resting_side",
                             [](const PyTrade& t) { return side_name(t.resting_side); })
      .def_readonly("displayed", &PyTrade::displayed);

  py::class_<GeneratedFeed>(m, "Feed", "A synthetic ITCH 5.0 capture held in memory.")
      .def_property_readonly("data",
                             [](const GeneratedFeed& f) {
                               return py::bytes(reinterpret_cast<const char*>(f.data.data()),
                                                f.data.size());
                             })
      .def_readonly("messages", &GeneratedFeed::messages)
      .def_readonly("digest", &GeneratedFeed::digest)
      .def_readonly("symbols", &GeneratedFeed::symbols)
      .def(
          "save",
          [](const GeneratedFeed& f, const std::string& path) {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file.write(reinterpret_cast<const char*>(f.data.data()),
                       static_cast<std::streamsize>(f.data.size()));
            if (!file) {
              throw std::runtime_error("cannot write " + path);
            }
          },
          py::arg("path"));

  m.def(
      "generate_feed",
      [](std::uint32_t symbols, std::uint64_t messages, std::uint64_t seed) {
        GeneratorOptions options;
        options.symbols = symbols;
        options.messages = messages;
        options.seed = seed;
        py::gil_scoped_release release;
        return generate_feed(options);
      },
      py::arg("symbols") = 8, py::arg("messages") = 1'000'000, py::arg("seed") = 42,
      "Generate a deterministic synthetic ITCH 5.0 feed.");

  m.def(
      "replay",
      [](const std::string& path, bool threaded, double rate) {
        BookBuilder builder;
        ReplayOptions options;
        options.threaded = threaded;
        options.messages_per_second = rate;
        ReplayResult result;
        {
          py::gil_scoped_release release;
          result = replay_file(path, builder, options);
        }
        py::dict out;
        out["ok"] = result.ok();
        out["messages"] = result.messages;
        out["seconds"] = result.seconds;
        out["messages_per_second"] = result.messages_per_second();
        out["latency_p50_ns"] = result.latency_ns.percentile(50.0);
        out["latency_p99_ns"] = result.latency_ns.percentile(99.0);
        out["latency_p999_ns"] = result.latency_ns.percentile(99.9);
        out["books"] = builder.book_count();
        out["digest"] = builder.digest();
        return out;
      },
      py::arg("path"), py::arg("threaded") = false, py::arg("rate") = 0.0,
      "Replay a capture file at full speed (or at `rate` messages per second) "
      "and return throughput and latency statistics.");

  py::class_<PyReplayer>(m, "Replayer", "Steps through a capture and exposes the books.")
      .def(py::init<const std::string&>(), py::arg("path"))
      .def_static(
          "from_bytes",
          [](const py::bytes& data) {
            const std::string_view view = data;
            return std::make_unique<PyReplayer>(
                std::vector<std::uint8_t>(view.begin(), view.end()));
          },
          py::arg("data"))
      .def(
          "advance", [](PyReplayer& r, std::uint64_t n) { return r.get().advance(n); },
          py::arg("max_messages"),
          "Apply up to max_messages. Returns how many were applied; 0 at the end.")
      .def(
          "advance_until",
          [](PyReplayer& r, std::uint64_t ts) { return r.get().advance_until(ts); },
          py::arg("timestamp_ns"), "Apply messages until the exchange clock reaches timestamp_ns.")
      .def(
          "run",
          [](PyReplayer& r) {
            std::uint64_t total = 0;
            while (const std::uint64_t n = r.get().advance(1u << 20)) {
              total += n;
            }
            return total;
          },
          "Apply every remaining message.")
      .def(
          "on_trade",
          [](PyReplayer& r, std::function<void(const PyTrade&)> callback) {
            if (!callback) {
              r.get().builder().set_trade_callback(nullptr);
              return;
            }
            BookBuilder* builder = &r.get().builder();
            builder->set_trade_callback(
                [builder, callback = std::move(callback)](const TradePrint& p) {
                  callback(PyTrade{p.exchange_ts_ns, to_string(builder->symbol_of(p.locate)),
                                   to_double(p.price), p.qty, p.resting_side, p.displayed});
                });
          },
          py::arg("callback"), "Call callback(Trade) for every execution. Pass None to stop.")
      .def_property_readonly("done", [](PyReplayer& r) { return r.get().done(); })
      .def_property_readonly("messages", [](PyReplayer& r) { return r.get().messages(); })
      .def_property_readonly("timestamp_ns",
                             [](PyReplayer& r) { return r.get().builder().last_exchange_ts_ns(); })
      .def_property_readonly("symbols", [](PyReplayer& r) { return r.get().builder().symbols(); })
      .def_property_readonly("digest", [](PyReplayer& r) { return r.get().builder().digest(); })
      .def(
          "best_bid",
          [](PyReplayer& r, const std::string& symbol) { return r.book(symbol).best(Side::Buy); },
          py::arg("symbol"))
      .def(
          "best_ask",
          [](PyReplayer& r, const std::string& symbol) { return r.book(symbol).best(Side::Sell); },
          py::arg("symbol"))
      .def(
          "depth",
          [](PyReplayer& r, const std::string& symbol, const std::string& side,
             std::size_t levels) { return depth(r.book(symbol), parse_side(side), levels); },
          py::arg("symbol"), py::arg("side"), py::arg("levels") = 5,
          "Up to `levels` price levels on one side, best first.")
      .def(
          "order_count",
          [](PyReplayer& r, const std::string& symbol) { return r.book(symbol).order_count(); },
          py::arg("symbol"));

  py::class_<Fill>(m, "Fill", "One match produced by the matching engine.")
      .def_readonly("resting_id", &Fill::resting_id)
      .def_readonly("aggressor_id", &Fill::aggressor_id)
      .def_property_readonly("aggressor_side",
                             [](const Fill& f) { return side_name(f.aggressor_side); })
      .def_property_readonly("price", [](const Fill& f) { return to_double(f.price); })
      .def_readonly("qty", &Fill::qty);

  py::class_<SubmitResult>(m, "SubmitResult")
      .def_readonly("accepted", &SubmitResult::accepted)
      .def_readonly("filled", &SubmitResult::filled)
      .def_readonly("resting", &SubmitResult::resting);

  py::class_<MatchingEngine>(m, "MatchingEngine", "Price-time priority matching engine.")
      .def(py::init<>())
      .def("on_fill", &MatchingEngine::set_fill_callback, py::arg("callback"),
           "Call callback(Fill) for every match.")
      .def(
          "submit_limit",
          [](MatchingEngine& e, OrderId id, const std::string& side, double price, Qty qty) {
            return e.submit_limit(id, parse_side(side), to_price(price), qty);
          },
          py::arg("order_id"), py::arg("side"), py::arg("price"), py::arg("qty"))
      .def(
          "submit_market",
          [](MatchingEngine& e, OrderId id, const std::string& side, Qty qty) {
            return e.submit_market(id, parse_side(side), qty);
          },
          py::arg("order_id"), py::arg("side"), py::arg("qty"))
      .def("cancel", &MatchingEngine::cancel, py::arg("order_id"))
      .def(
          "modify",
          [](MatchingEngine& e, OrderId id, double price, Qty qty) {
            return e.modify(id, to_price(price), qty);
          },
          py::arg("order_id"), py::arg("price"), py::arg("qty"))
      .def("best_bid", [](const MatchingEngine& e) { return e.book().best(Side::Buy); })
      .def("best_ask", [](const MatchingEngine& e) { return e.book().best(Side::Sell); })
      .def(
          "depth",
          [](const MatchingEngine& e, const std::string& side, std::size_t levels) {
            return depth(e.book(), parse_side(side), levels);
          },
          py::arg("side"), py::arg("levels") = 5);
}
