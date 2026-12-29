"""Backtest a toy strategy against a replayed order book.

The strategy watches top-of-book imbalance on one symbol:

    imbalance = bid_qty / (bid_qty + ask_qty)

When the bid side is much heavier it buys at the ask; when the ask side is much
heavier it sells at the bid. Fills are assumed at the touch for a fixed clip
size, and the position is marked to the mid price.

This is a demonstration of the API, not a trading idea. The default input is a
synthetic feed whose order flow is random, so the P&L is expected to be roughly
the spread paid. Point it at a real capture with --file to do something useful.

    python examples/backtest.py
    python examples/backtest.py --file capture.itch --symbol AAPL
"""

import argparse

import itchbook

CLIP = 100           # shares per trade
MAX_POSITION = 1_000
STEP_NS = 10_000_000  # evaluate every 10 ms of exchange time


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--file", help="ITCH 5.0 capture; default is a synthetic feed")
    parser.add_argument("--symbol", help="symbol to trade; default is the first in the feed")
    parser.add_argument("--messages", type=int, default=1_000_000,
                        help="size of the synthetic feed")
    parser.add_argument("--threshold", type=float, default=0.7,
                        help="imbalance needed to trade, between 0.5 and 1")
    args = parser.parse_args()

    if args.file:
        replayer = itchbook.Replayer(args.file)
    else:
        feed = itchbook.generate_feed(symbols=4, messages=args.messages, seed=42)
        replayer = itchbook.Replayer.from_bytes(feed.data)

    # Let the book fill before trading, and find out which symbols exist.
    replayer.advance(20_000)
    symbol = args.symbol or replayer.symbols[0]

    market_volume = 0

    def on_trade(trade):
        nonlocal market_volume
        if trade.symbol == symbol:
            market_volume += trade.qty

    replayer.on_trade(on_trade)

    position = 0
    cash = 0.0
    trades = 0
    mid = 0.0

    while not replayer.done:
        replayer.advance_until(replayer.timestamp_ns + STEP_NS)
        bid = replayer.best_bid(symbol)
        ask = replayer.best_ask(symbol)
        if bid is None or ask is None:
            continue
        mid = (bid.price + ask.price) / 2
        imbalance = bid.qty / (bid.qty + ask.qty)

        if imbalance > args.threshold and position < MAX_POSITION:
            position += CLIP
            cash -= CLIP * ask.price
            trades += 1
        elif imbalance < 1 - args.threshold and position > -MAX_POSITION:
            position -= CLIP
            cash += CLIP * bid.price
            trades += 1

    pnl = cash + position * mid
    print(f"symbol            {symbol}")
    print(f"messages replayed {replayer.messages:,}")
    print(f"market volume     {market_volume:,} shares")
    print(f"strategy trades   {trades:,}")
    print(f"final position    {position:+,} shares at mid {mid:.4f}")
    print(f"mark-to-mid P&L   {pnl:+,.2f}")


if __name__ == "__main__":
    main()
