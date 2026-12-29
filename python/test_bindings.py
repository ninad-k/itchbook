"""Smoke test for the Python bindings. Runs with plain `python`, no pytest."""

import os
import tempfile

import itchbook


def test_generate_and_replay():
    feed = itchbook.generate_feed(symbols=4, messages=50_000, seed=3)
    assert feed.messages > 50_000
    assert feed.symbols == ["SYM000", "SYM001", "SYM002", "SYM003"]

    replayer = itchbook.Replayer.from_bytes(feed.data)
    assert replayer.advance(1_000) == 1_000
    assert not replayer.done
    assert replayer.run() == feed.messages - 1_000
    assert replayer.done
    assert replayer.messages == feed.messages
    assert replayer.digest == feed.digest
    assert replayer.symbols == feed.symbols

    bid = replayer.best_bid("SYM001")
    ask = replayer.best_ask("SYM001")
    assert bid is not None and ask is not None
    assert bid.price < ask.price
    assert bid.price_raw == round(bid.price * itchbook.PRICE_SCALE)

    bids = replayer.depth("SYM001", "buy", 5)
    asks = replayer.depth("SYM001", "sell", 5)
    assert bids[0].price == bid.price
    assert [l.price for l in bids] == sorted((l.price for l in bids), reverse=True)
    assert [l.price for l in asks] == sorted(l.price for l in asks)
    assert replayer.order_count("SYM001") > 0

    try:
        replayer.best_bid("NOPE")
    except KeyError:
        pass
    else:
        raise AssertionError("expected KeyError for an unknown symbol")


def test_trade_callback():
    feed = itchbook.generate_feed(symbols=2, messages=20_000, seed=5)
    replayer = itchbook.Replayer.from_bytes(feed.data)
    trades = []
    replayer.on_trade(trades.append)
    replayer.run()
    assert trades
    assert {t.symbol for t in trades} <= set(feed.symbols)
    assert all(t.qty > 0 and t.price > 0 for t in trades)
    assert all(t.resting_side in ("buy", "sell") for t in trades)
    timestamps = [t.timestamp_ns for t in trades]
    assert timestamps == sorted(timestamps)


def test_file_replay():
    feed = itchbook.generate_feed(symbols=3, messages=30_000, seed=9)
    with tempfile.TemporaryDirectory() as directory:
        path = os.path.join(directory, "capture.itch")
        feed.save(path)

        for threaded in (False, True):
            stats = itchbook.replay(path, threaded=threaded)
            assert stats["ok"]
            assert stats["messages"] == feed.messages
            assert stats["digest"] == feed.digest
            assert stats["messages_per_second"] > 0

        replayer = itchbook.Replayer(path)
        replayer.run()
        assert replayer.digest == feed.digest
        del replayer  # release the file mapping before the directory is removed


def test_matching_engine():
    engine = itchbook.MatchingEngine()
    fills = []
    engine.on_fill(fills.append)

    assert engine.submit_limit(1, "sell", 100.10, 300).resting == 300
    assert engine.submit_limit(2, "sell", 100.20, 300).accepted
    assert engine.best_ask().price == 100.10

    result = engine.submit_limit(3, "buy", 100.15, 500)
    assert result.filled == 300 and result.resting == 200
    assert len(fills) == 1
    assert fills[0].resting_id == 1 and fills[0].aggressor_id == 3
    assert fills[0].price == 100.10 and fills[0].qty == 300
    assert fills[0].aggressor_side == "buy"

    assert engine.best_bid().price == 100.15
    assert engine.modify(3, 100.15, 100).resting == 100  # size down in place
    assert engine.submit_market(4, "sell", 1_000).filled == 100
    assert engine.best_bid() is None
    assert engine.cancel(2) and not engine.cancel(2)
    assert not engine.submit_limit(5, "buy", 100.0, 0).accepted

    try:
        engine.submit_limit(6, "sideways", 100.0, 100)
    except ValueError:
        pass
    else:
        raise AssertionError("expected ValueError for a bad side")


if __name__ == "__main__":
    tests = [value for name, value in sorted(globals().items()) if name.startswith("test_")]
    for test in tests:
        test()
        print(f"ok  {test.__name__}")
    print(f"{len(tests)} tests passed")
