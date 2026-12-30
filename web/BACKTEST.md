# Historical replay

In Strategies, select a saved market and expand **Backtest** above the list. Choose UTC dates through today (only closed candles are included), initial equity in quote currency and a fee percentage per fill. Run with public Binance spot history or select Local CSV. The browser uses saved values, including paused configurations. Unsaved drafts, account balances and live positions are excluded. Running a replay does not pause an active bot.

CSV files stay local. Use the displayed symbol and smallest configured interval, with contiguous ascending candle open times. The file must cover every selected closed interval. Extra days are ignored. Use Unix seconds, milliseconds or UTC ISO timestamps ending in Z. Example format for one hourly row

```csv
time,open,high,low,close,volume
2024-01-01T00:00:00Z,100,103,99,102,200
```

The TypeScript port follows MarketAnalyzer.cpp and main.cpp for Wilder RSI, hammer shadows, volume against 20 prior bars, direction and adverse entry spacing. Larger frames are built from completed base bars on UTC boundaries. Warm-up starts inside the selected period. RSI uses up to max(50, 3 × period) closes once period + 1 are available. At most one signal is taken per base close, with hammer reuse gated by a new hammer candle. Unlike worker polling, intrabar signals are excluded.

Entries fill at the next open. Each entry is one trade. The target is computed per entry or from the average open price on that side, including new entries before checking the candle range. A touch fills at the target, even on a gap. Exit markers sit on the fill candle. Its end time estimates exit time and duration. Remaining trades exit at the last close. Equity includes open P/L and paid fees. Drawdown uses the running peak including starting capital and close samples only.

Fixed size, independent long and short books, no capital constraint, liquidation, funding, spread, slippage or exchange rounding. Equity can go negative. Binance spot may differ from Bitunix futures. CSV can supply futures data. Limits are 30,000 selected bars, 16 MB CSV and 1,000 concurrent entries per side.

From web, run `node --test tests/*.mjs` with Node 22.18+ and `npm run build` after installing dependencies.
