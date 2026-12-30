import type { BotConfig } from "./api";

export type Candle = {
  time: number;
  open: number;
  high: number;
  low: number;
  close: number;
  volume: number;
};
type Side = "LONG" | "SHORT";
type Entry = { side: Side; time: number; price: number; fee: number };
type Trade = Entry & { exit: number; end: number; net: number; reason: string };
const frames: Record<string, number> = {
  "1m": 1,
  "5m": 5,
  "15m": 15,
  "1h": 60,
  "4h": 240,
};
export const day = 86400000;

export function setup(bot: BotConfig) {
  // Match BotConfig.java defaults for older saved strategies.
  const raw = bot.parameters ?? {};
  const timeframe = raw.timeframe ?? "1h";
  const params = {
    trading_side: raw.trading_side ?? "BOTH",
    take_profit_scope: raw.take_profit_scope ?? "CYCLE",
    rsi_indicators: raw.rsi_indicators?.slice(0, 3) ?? [
      {
        period: raw.rsi_period ?? 14,
        oversold: raw.rsi_oversold ?? 30,
        overbought: raw.rsi_overbought ?? 70,
        timeframe,
      },
    ],
    hammer_indicators: raw.hammer_indicators?.slice(0, 3) ?? [
      {
        timeframe:
          (raw as { hammer_timeframe?: string }).hammer_timeframe ?? timeframe,
        multiplier: 1.5,
      },
    ],
    volume_indicators: raw.volume_indicators?.slice(0, 3) ?? [
      { timeframe, multiplier: 1.5 },
    ],
  };
  const {
    rsi_indicators: r,
    hammer_indicators: h,
    volume_indicators: v,
    trading_side,
    take_profit_scope,
  } = params;
  const indicators = [...r, ...h, ...v];
  if (
    !r.length ||
    indicators.some((i) => !Object.hasOwn(frames, i.timeframe)) ||
    r.some(
      (i) =>
        !Number.isInteger(i.period) ||
        i.period < 1 ||
        i.period > 500 ||
        !(i.oversold >= 0 && i.oversold < i.overbought && i.overbought <= 100),
    ) ||
    [...h, ...v].some((i) => !(i.multiplier > 0)) ||
    !["LONG", "SHORT", "BOTH"].includes(trading_side) ||
    !["TRADE", "CYCLE"].includes(take_profit_scope) ||
    !(
      bot.trade_quantity > 0 &&
      bot.take_profit_percentage > 0 &&
      bot.take_profit_percentage < 100 &&
      bot.price_step_percentage >= 0 &&
      bot.price_step_percentage <= 100
    )
  )
    throw Error(
      "Check saved settings. Replay requires RSI (period 1–500), valid filters, quantity, step and TP.",
    );
  const intervals = [...new Set(indicators.map((i) => i.timeframe))].sort(
    (a, b) => frames[a] - frames[b],
  );
  return {
    params,
    intervals,
    frame: intervals[0],
    step: frames[intervals[0]] * 60000,
  };
}

export function csv(text: string): Candle[] {
  const lines = text.trim().split(/\r?\n/);
  if (/^(time|timestamp|open_time|date),/i.test(lines[0])) lines.shift();
  return lines.map((line, i) => {
    const fields = line.split(",").map((x) => x.trim());
    if (fields.length !== 6 || fields.includes(""))
      throw Error("Expected six CSV fields in data row " + (i + 1));
    const [stamp, ...values] = fields;
    const time = /^\d{10}$/.test(stamp)
      ? Number(stamp) * 1000
      : /^\d{13}$/.test(stamp)
        ? Number(stamp)
        : stamp.endsWith("Z")
          ? Date.parse(stamp)
          : NaN;
    const [open, high, low, close, volume] = values.map(Number);
    return { time, open, high, low, close, volume };
  });
}

export function replayRange(
  from: string,
  through: string,
  step: number,
  now = Date.now(),
) {
  const start = Date.parse(from),
    until = Date.parse(through);
  const end = Math.min(until + day, Math.floor(now / step) * step);
  if (!(start < end && until <= now && (end - start) / step <= 30000))
    throw Error(
      "Select dates with closed UTC candles. Maximum " +
        Math.floor((30000 * step) / day) +
        " full days at this interval.",
    );
  return { start, end };
}

export async function history(
  symbol: string,
  frame: string,
  start: number,
  end: number,
  signal: AbortSignal,
) {
  const rows: Candle[] = [];
  while (start < end) {
    const query = new URLSearchParams({
      symbol,
      interval: frame,
      startTime: String(start),
      endTime: String(end - 1),
      limit: "1000",
    });
    const response = await fetch(
      "https://data-api.binance.vision/api/v3/klines?" + query,
      { credentials: "omit", signal },
    );
    if (!response.ok)
      throw Error("Binance HTTP " + response.status + " — try CSV.");
    const page = await response.json();
    if (!Array.isArray(page) || !page.length)
      throw Error(
        "Missing history at " +
          new Date(start).toISOString() +
          " — shorten the range or use CSV.",
      );
    for (const row of page) {
      const [time, open, high, low, close, volume] = row
        .slice(0, 6)
        .map(Number);
      rows.push({ time, open, high, low, close, volume });
    }
    const next = rows[rows.length - 1].time + frames[frame] * 60000;
    if (!(next > start) || rows.length > 30000)
      throw Error("Invalid history page.");
    start = next;
  }
  return rows;
}

// MarketAnalyzer.cpp — Wilder seed and smoothing over the worker's rolling window.
export function rsi(bars: Candle[], period: number) {
  const first = Math.max(0, bars.length - Math.max(50, period * 3));
  if (bars.length - first <= period) return NaN;
  let gain = 0,
    loss = 0;
  for (let j = first + 1; j < bars.length; j++) {
    const diff = bars[j].close - bars[j - 1].close;
    const weight = j - first <= period ? 1 : (period - 1) / period;
    gain = gain * weight + Math.max(diff, 0) / period;
    loss = loss * weight + Math.max(-diff, 0) / period;
  }
  return loss === 0 ? 100 : 100 - 100 / (1 + gain / loss);
}

export function replay(
  bot: BotConfig,
  input: Candle[],
  start: number,
  end: number,
  capital: number,
  feePct: number,
) {
  const { intervals, step, params: p } = setup(bot);
  const qty = bot.trade_quantity,
    rate = feePct / 100;
  if (!(
    capital > 0 &&
    Number.isFinite(capital) &&
    feePct >= 0 &&
    feePct < 100 &&
    start < end &&
    end <= Date.now() &&
    (end - start) / step <= 30000
  ))
    throw Error("Check dates, capital and fees. Maximum 30,000 closed bars.");
  if (input.some((b) => !Number.isSafeInteger(b.time)))
    throw Error(
      "Use UTC timestamps in seconds, milliseconds or ISO ending in Z.",
    );
  const bars = input.filter((b) => b.time >= start && b.time < end);
  const gap = bars.findIndex((b, i) => b.time !== start + i * step);
  if (gap >= 0 || bars.length * step !== end - start)
    throw Error(
      "Expected ascending, uninterrupted data. Check candle at " +
        new Date(start + (gap >= 0 ? gap : bars.length) * step).toISOString(),
    );
  if (
    !bars.length ||
    bars.length * step !== end - start ||
    bars.some(
      (b, i) =>
        b.time !== start + i * step ||
        !Object.values(b).every(Number.isFinite) ||
        b.low <= 0 ||
        b.volume < 0 ||
        b.low > Math.min(b.open, b.close) ||
        b.high < Math.max(b.open, b.close),
    )
  )
    throw Error(
      "Expected complete, ascending OHLCV data for the selected UTC dates and interval. Check gaps, duplicates and prices.",
    );
  const closed: Record<string, Candle[]> = {};
  for (const frame of intervals) closed[frame] = [];
  const book: Record<Side, Entry[]> = { LONG: [], SHORT: [] };
  const trades: Trade[] = [],
    equity = [capital];
  let cash = capital,
    fees = 0,
    peak = capital,
    drawdown = 0,
    pending: Side | null = null,
    ready = 0;
  const lastHammer = new Map<string, number>();
  for (const [index, b] of bars.entries()) {
    const final = index === bars.length - 1;
    if (pending) {
      if (book[pending].length >= 1000)
        throw Error("Over 1,000 open entries per side. Shorten the range.");
      const fee = b.open * qty * rate;
      fees += fee;
      cash -= fee;
      book[pending].push({ side: pending, time: b.time, price: b.open, fee });
      pending = null;
    }
    let unrealized = 0;
    for (const side of ["LONG", "SHORT"] as const) {
      const entries = book[side],
        sign = side === "LONG" ? 1 : -1;
      if (!entries.length) continue;
      const avg = entries.reduce((sum, e) => sum + e.price, 0) / entries.length;
      book[side] = entries.filter((e) => {
        const target =
          (p.take_profit_scope === "CYCLE" ? avg : e.price) *
          (1 + (sign * bot.take_profit_percentage) / 100);
        // A decimal touch such as 100 × 1.1 can differ by one binary ULP.
        const tolerance = Number.EPSILON * target * 4;
        const hit =
          sign === 1
            ? b.high >= target - tolerance
            : b.low <= target + tolerance;
        if (!hit && !final) {
          unrealized += sign * (b.close - e.price) * qty;
          return true;
        }
        const exit = hit ? target : b.close,
          fee = exit * qty * rate,
          pnl = sign * (exit - e.price) * qty - fee;
        fees += fee;
        cash += pnl;
        trades.push({
          ...e,
          exit,
          end: b.time + step,
          net: pnl - e.fee,
          reason: hit ? "TP" : "End",
        });
        return false;
      });
    }
    const value = cash + unrealized;
    if (!Number.isFinite(value))
      throw Error("Invalid equity. Check input values.");
    equity.push(value);
    peak = Math.max(peak, value);
    drawdown = Math.max(drawdown, (100 * (peak - value)) / peak);
    if (final) break;

    // Publish higher timeframes only after the last constituent bar has closed.
    for (const frame of intervals) {
      const width = frames[frame] * 60000,
        count = width / step;
      if ((b.time + step) % width || index + 1 < count) continue;
      const group = bars.slice(index + 1 - count, index + 1);
      closed[frame].push({
        time: group[0].time,
        open: group[0].open,
        close: b.close,
        high: Math.max(...group.map((x) => x.high)),
        low: Math.min(...group.map((x) => x.low)),
        volume: group.reduce((sum, x) => sum + x.volume, 0),
      });
    }
    const rs = p.rsi_indicators.map((i) => rsi(closed[i.timeframe], i.period));
    const h = p.hammer_indicators,
      v = p.volume_indicators;
    if (
      rs.some(Number.isNaN) ||
      h.some((i) => !closed[i.timeframe].length) ||
      v.some((i) => closed[i.timeframe].length < 21)
    )
      continue;
    ready++;
    if (
      !v.every((i) => {
        const series = closed[i.timeframe];
        const avg =
          series.slice(-21, -1).reduce((sum, x) => sum + x.volume, 0) / 20;
        return avg > 0 && series.at(-1)!.volume >= avg * i.multiplier;
      })
    )
      continue;
    if (
      h.length &&
      !h.some(
        (i) => lastHammer.get(i.timeframe) !== closed[i.timeframe].at(-1)!.time,
      )
    )
      continue;
    for (const side of ["LONG", "SHORT"] as const) {
      const long = side === "LONG";
      if (p.trading_side !== "BOTH" && p.trading_side !== side) continue;
      if (
        !p.rsi_indicators.every((i, j) =>
          long ? rs[j] <= i.oversold : rs[j] >= i.overbought,
        )
      )
        continue;
      if (
        !h.every((i) => {
          const c = closed[i.timeframe].at(-1)!;
          const body = Math.abs(c.open - c.close),
            lower = Math.min(c.open, c.close) - c.low,
            upper = c.high - Math.max(c.open, c.close);
          return (
            body > 0 &&
            (long ? lower > upper : upper > lower) &&
            (long ? lower : upper) >= body * i.multiplier
          );
        })
      )
        continue;
      const last = book[side].at(-1),
        distance = bot.price_step_percentage / 100;
      if (
        last &&
        distance &&
        (long
          ? b.close >
            last.price * (1 - distance) + 4 * Number.EPSILON * last.price
          : b.close <
            last.price * (1 + distance) - 4 * Number.EPSILON * last.price)
      )
        continue;
      pending = side;
      for (const i of h)
        lastHammer.set(i.timeframe, closed[i.timeframe].at(-1)!.time);
      break;
    }
  }
  if (!ready)
    throw Error("Insufficient indicator warm-up. Extend the date range.");
  return {
    equity,
    trades,
    fees,
    drawdown,
    returnPct: (100 * (cash - capital)) / capital,
    ready,
  };
}

export function executions(t: Trade) {
  const long = t.side === "LONG";
  return [
    { time: t.time, price: t.price, buy: long },
    { time: t.end, price: t.exit, buy: !long },
  ];
}

export function reportStats(trades: Trade[]) {
  return {
    averageMs: trades.length
      ? trades.reduce((sum, t) => sum + t.end - t.time, 0) / trades.length
      : 0,
    wins: trades.filter((t) => t.net > 0).length,
  };
}
