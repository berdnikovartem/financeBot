import test from "node:test";
import assert from "node:assert/strict";
import {
  replay,
  replayRange,
  executions,
  csv,
  reportStats,
  history,
  rsi,
} from "../src/backtest.ts";
const hour = 3600000;
const config = {
  trade_quantity: 1,
  take_profit_percentage: 10,
  price_step_percentage: 0,
  parameters: {
    trading_side: "BOTH",
    take_profit_scope: "TRADE",
    rsi_indicators: [
      { period: 2, oversold: 30, overbought: 70, timeframe: "1h" },
    ],
    hammer_indicators: [],
    volume_indicators: [],
  },
};
function bars(prices) {
  return prices.map((price, i) => ({
    time: i * hour,
    open: price,
    high: price,
    low: price,
    close: price,
    volume: 1,
  }));
}
function run(data, params = {}, extra = {}, fee = 0) {
  return replay(
    { ...config, ...extra, parameters: { ...config.parameters, ...params } },
    data,
    0,
    data.length * hour,
    1000,
    fee,
  );
}
function near(a, b) {
  assert.ok(Math.abs(a - b) < 1e-8, a + " vs " + b);
}
test("Wilder smoothing", () => near(rsi(bars([10, 12, 11, 12]), 2), 80));
test("long enters next open, pays both fees, marks drawdown and closes at range end", () => {
  const data = bars([110, 105, 100, 90]);
  data[2].high = 500;
  data[3].low = data[3].close = 80;
  const r = run(data, {}, {}, 1);
  const t = r.trades[0];
  assert.equal(t.time, 3 * hour);
  assert.equal(t.price, 90);
  assert.equal(t.reason, "End");
  near(r.fees, 1.7);
  near(t.net, -11.7);
  near(r.drawdown, 1.17);
  near(r.returnPct, -1.17);
  assert.deepEqual(
    executions(t).map((x) => x.buy),
    [true, false],
  );
});
test("short sells first then buys at TP on entry bar", () => {
  const data = bars([80, 90, 95, 100]);
  data[3].low = 89;
  const r = run(data);
  assert.deepEqual(executions(r.trades[0]), [
    { time: 3 * hour, price: 100, buy: false },
    { time: 4 * hour, price: 90, buy: true },
  ]);
  assert.equal(r.trades[0].net, 10);
  assert.equal(reportStats(r.trades).averageMs, hour);
  assert.equal(run(data, { trading_side: "LONG" }).trades.length, 0);
});
test("step and cycle average versus independent targets", () => {
  const data = bars([120, 115, 110, 100, 90]);
  data[4].high = 105;
  const cycle = run(data, { take_profit_scope: "CYCLE" });
  assert.deepEqual(
    cycle.trades.map((t) => t.reason),
    ["TP", "TP"],
  );
  near(cycle.trades[0].exit, 104.5);
  assert.equal(reportStats(cycle.trades).averageMs, 1.5 * hour);
  assert.equal(run(data).trades.filter((t) => t.reason === "TP").length, 1);
  assert.equal(run(data, {}, { price_step_percentage: 5 }).trades.length, 1);
});
test("4h hammer cannot be used before close or reused for another entry", () => {
  const data = bars([110, 108, 105, 100, 99, 98, 97]);
  data[3].low = 75;
  const opts = { hammer_indicators: [{ timeframe: "4h", multiplier: 2 }] };
  assert.deepEqual(
    run(data, opts).trades.map((t) => t.time),
    [4 * hour],
  );
  data[3].low = 100;
  assert.equal(run(data, opts).trades.length, 0);
});
test("volume compares with 20 preceding candles", () => {
  const data = bars(Array.from({ length: 22 }, (_, i) => 100 - i));
  const opts = { volume_indicators: [{ timeframe: "1h", multiplier: 2 }] };
  assert.equal(run(data, opts).trades.length, 0);
  data[20].volume = 2;
  assert.equal(run(data, opts).trades[0].time, 21 * hour);
});
test("CSV and input rejection", () => {
  assert.equal(
    csv("time,open,high,low,close,volume\n1704067200,1,2,1,2,0")[0].time,
    1704067200000,
  );
  assert.throws(() => csv("1,2,3"));
  const data = bars([1, 2, 3, 4]);
  data[1].time = 0;
  assert.throws(() => run(data), /ascending/);
  assert.throws(() => run(bars([1, 2, 3])), /warm-up/);
  assert.throws(
    () => run(bars([1, 2, 3, 4]), { trading_side: "BAD" }),
    /settings/,
  );
});
test("public pagination advances by interval and omits credentials", async (t) => {
  const times = [];
  t.mock.method(globalThis, "fetch", async (url, opts) => {
    assert.equal(opts.credentials, "omit");
    const time = Number(new URL(url).searchParams.get("startTime"));
    times.push(time);
    return Response.json([[time, 1, 1, 1, 1, 1]]);
  });
  await history("BTCUSDT", "1h", 0, 2 * hour, new AbortController().signal);
  assert.deepEqual(times, [0, hour]);
});
test("later prices cannot change prior fills or marked equity", () => {
  const first = bars([100, 110, 120, 130, 140, 150]);
  const second = bars([100, 110, 120, 130, 80, 60]);
  const a = run(first),
    b = run(second);
  assert.deepEqual(a.equity.slice(0, 5), b.equity.slice(0, 5));
  assert.deepEqual(executions(a.trades[0])[0], executions(b.trades[0])[0]);
});
test("CSV outside selected dates is ignored, including warm-up", () => {
  const data = bars([50, 100, 90, 80, 70, 60, 10]);
  const r = replay(config, data, hour, 6 * hour, 1000, 0);
  assert.equal(r.equity.length, 6);
  assert.equal(r.trades[0].time, 4 * hour);
  assert.equal(r.trades[0].end, 6 * hour);
});
test("exact long target touch is not lost to floating point", () => {
  const data = bars([120, 110, 105, 100]);
  data[3].high = 110;
  const r = run(data, {}, {}, 0.05);
  assert.equal(r.trades[0].reason, "TP");
  near(r.fees, 0.105);
  near(r.equity.at(-1), 1009.895);
});
test("short marked gain then loss draws down from peak, including both fees", () => {
  const data = bars([80, 90, 95, 100, 110]);
  data[3].low = data[3].close = 96;
  const r = run(
    data,
    { trading_side: "SHORT" },
    { trade_quantity: 2, price_step_percentage: 20 },
    0.1,
  );
  assert.equal(r.trades.length, 1);
  near(r.equity[4], 1007.8);
  near(r.equity[5], 979.58);
  near(r.fees, 0.42);
  near(r.trades[0].net, -20.42);
  near(r.returnPct, -2.042);
  near(r.drawdown, (100 * 28.22) / 1007.8);
});
test("short cycle averages equal lots and closes at shared target", () => {
  const data = bars([70, 80, 90, 100, 110]);
  data[3].high = data[3].close = 110;
  data[4].low = 94.5;
  const r = run(
    data,
    { take_profit_scope: "CYCLE" },
    { price_step_percentage: 10 },
    0.1,
  );
  assert.equal(r.trades.length, 2);
  for (const t of r.trades) near(t.exit, 94.5);
  near(r.fees, 0.399);
  near(r.equity.at(-1), 1020.601);
  near(
    r.trades.reduce((sum, t) => sum + t.net, 0),
    20.601,
  );
});
test("today stops before the forming candle, including exact hourly boundaries", () => {
  const start = Date.parse("2026-12-14");
  for (const offset of [0, 1234567]) {
    const now = start + 28 * hour + offset;
    assert.deepEqual(replayRange("2026-12-14", "2026-12-15", hour, now), {
      start,
      end: start + 28 * hour,
    });
    assert.equal(
      replayRange("2026-12-14", "2026-12-14", hour, now).end,
      start + 24 * hour,
    );
    assert.throws(() => replayRange("2026-12-14", "2026-12-16", hour, now));
  }
});
test("missing bars identify the first expected UTC time", () => {
  const series = bars([1, 2, 3, 4, 5]);
  series.splice(2, 1);
  assert.throws(() => run(series), /1970-01-01T02:00/);
});
