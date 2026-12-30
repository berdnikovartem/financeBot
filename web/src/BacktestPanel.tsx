import { useEffect, useRef, useState } from "react";
import {
  createChart,
  CandlestickSeries,
  AreaSeries,
  CrosshairMode,
  LineStyle,
  type SeriesMarker,
  createSeriesMarkers,
  type UTCTimestamp,
} from "lightweight-charts";
import type { BotConfig } from "./api";
import {
  csv,
  day,
  executions,
  history,
  replay,
  replayRange,
  reportStats,
  setup,
  type Candle,
} from "./backtest";
import "./backtest.css";

type Report = ReturnType<typeof replay> & {
  bars: Candle[];
  step: number;
  frame: string;
  unit: string;
  description: string;
  source: string;
};
const utc = (ms: number) =>
  new Date(ms).toISOString().slice(0, 16).replace("T", " ");
const date = (days: number) => utc(Date.now() - days * day).slice(0, 10);
const stamp = (ms: number) => (ms / 1000) as UTCTimestamp;
const fmt = (n: number) =>
  n.toLocaleString("en-US", { maximumSignificantDigits: 10 });
function duration(ms: number) {
  const m = Math.round(ms / 60000);
  return [
    m >= 1440 ? Math.floor(m / 1440) + "d" : "",
    m >= 60 ? (Math.floor(m / 60) % 24) + "h" : "",
    (m % 60) + "m",
  ]
    .filter(Boolean)
    .join(" ");
}

const money = (n: number) =>
  n.toLocaleString("en-US", {
    minimumFractionDigits: 2,
    maximumFractionDigits: 2,
  });
type View = { start: number; end: number };
function Charts({ result, focus }: { result: Report; focus?: View }) {
  const [expanded, setExpanded] = useState(false);
  const tools = useRef<{
    zoom: (factor: number) => void;
    fit: () => void;
    focus: (v: View) => void;
  } | null>(null);
  const wrapper = useRef<HTMLDivElement>(null);
  useEffect(() => {
    const el = wrapper.current!;
    if (expanded) {
      el.setAttribute("popover", "manual");
      el.showPopover();
      return () => {
        el.hidePopover();
        el.removeAttribute("popover");
      };
    }
  }, [expanded]);
  useEffect(() => {
    if (!expanded) return;
    const escape = (event: KeyboardEvent) => {
      if (event.key === "Escape") setExpanded(false);
    };
    document.addEventListener("keydown", escape);
    return () => document.removeEventListener("keydown", escape);
  }, [expanded]);
  useEffect(() => {
    if (focus) {
      tools.current?.focus(focus);
      wrapper.current?.scrollIntoView({ block: "center" });
    }
  }, [focus]);

  const host = useRef<HTMLDivElement>(null);
  const tooltip = useRef<HTMLDivElement>(null);
  useEffect(() => {
    const el = host.current!,
      tip = tooltip.current!;
    const { bars, trades, step, equity } = result;
    const style = getComputedStyle(el);
    const token = (name: string) => style.getPropertyValue("--" + name).trim();
    const green = token("positive"),
      red = token("negative"),
      stroke = token("stroke-soft");
    const chart = createChart(el, {
      handleScroll: {
        mouseWheel: false,
        pressedMouseMove: true,
        horzTouchDrag: true,
        vertTouchDrag: false,
      },
      handleScale: {
        mouseWheel: false,
        pinch: true,
        axisPressedMouseMove: false,
      },
      width: el.clientWidth,
      height: el.clientHeight,
      layout: {
        background: { color: token("surface-panel") },
        textColor: token("text-secondary"),
        fontSize: 11,
        panes: { separatorColor: stroke, enableResize: false },
      },
      timeScale: {
        timeVisible: true,
        secondsVisible: false,
        minBarSpacing: 0.001,
        fixLeftEdge: true,
        fixRightEdge: true,
        borderColor: stroke,
      },
      rightPriceScale: {
        borderColor: stroke,
        scaleMargins: { top: 0.16, bottom: 0.14 },
      },
      grid: {
        vertLines: { color: "#ffffff06" },
        horzLines: { color: "#ffffff0b" },
      },
      crosshair: { mode: CrosshairMode.Normal },
    });
    const candles = chart.addSeries(CandlestickSeries, {
      upColor: green,
      downColor: red,
      wickUpColor: green,
      wickDownColor: red,
      borderVisible: false,
      priceFormat: {
        type: "custom",
        formatter: bars[0].open >= 100 ? money : fmt,
        minMove: 1e-10,
      },
    });
    candles.setData(bars.map((b) => ({ ...b, time: stamp(b.time) })));
    const fills = new Map<number, string[]>();
    const markers = new Map<string, SeriesMarker<UTCTimestamp>>();
    for (const trade of trades) {
      executions(trade).forEach(({ time, price, buy }, i) => {
        const bar = time - (i ? step : 0);
        const key = bar + "-" + buy;
        const label =
          (buy ? "Buy" : "Sell") +
          " " +
          fmt(price) +
          " · " +
          trade.side +
          " " +
          (i ? "exit" : "entry");
        fills.set(bar, [...(fills.get(bar) ?? []), label]);
        markers.set(key, {
          time: stamp(bar),
          position: buy ? "belowBar" : "aboveBar",
          shape: buy ? "arrowUp" : "arrowDown",
          color: buy ? "#60efb9" : "#ff868a",
          size: 1.35,
        });
      });
    }
    createSeriesMarkers(
      candles,
      [...markers.values()].sort((a, b) => a.time - b.time),
    );
    // Both panes share a single time scale. Balance is sampled at candle end.
    const curve = chart.addSeries(
      AreaSeries,
      {
        lineColor: "#56d9bb",
        lineWidth: 2,
        topColor: "#32cc9440",
        bottomColor: "#32cc9402",
        priceLineVisible: false,
        priceFormat: { type: "custom", formatter: money, minMove: 0.01 },
      },
      1,
    );
    curve.setData(
      equity.map((value, i) => ({
        time: stamp(bars[0].time + i * step),
        value,
      })),
    );
    curve.createPriceLine({
      price: equity[0],
      color: "#9daabd",
      lineWidth: 1,
      lineStyle: LineStyle.Dashed,
      axisLabelVisible: false,
      title: "Start " + money(equity[0]),
    });
    chart.panes()[0].setStretchFactor(1.55);
    chart.subscribeCrosshairMove(({ time, point }) => {
      if (!point || typeof time !== "number") {
        tip.hidden = true;
        return;
      }
      const index = Math.round((time * 1000 - bars[0].time) / step);
      const bar = bars[index];
      if (index < 0 || index >= equity.length) {
        tip.hidden = true;
        return;
      }
      const events = fills.get(time * 1000) ?? [];
      tip.textContent = [
        utc(time * 1000) + " UTC",
        "Equity before fills  " + money(equity[index]),
        ...(bar
          ? [
              "Open  " + fmt(bar.open) + "   Close  " + fmt(bar.close),
              "High  " + fmt(bar.high) + "   Low  " + fmt(bar.low),
              "Closing equity  " + money(equity[index + 1]),
            ]
          : []),
        ...events.slice(0, 4),
        ...(events.length > 4
          ? ["+" + (events.length - 4) + " more fills"]
          : []),
      ].join("\n");
      tip.style.left = point.x > el.clientWidth / 2 ? "12px" : "auto";
      tip.style.right = point.x > el.clientWidth / 2 ? "auto" : "12px";
      tip.hidden = false;
    });
    const axis = chart.timeScale();
    function range(from: number, to: number) {
      const length = Math.min(bars.length + 1, Math.max(6, to - from));
      const left = Math.max(-0.5, Math.min(bars.length + 0.5 - length, from));
      axis.setVisibleLogicalRange({ from: left, to: left + length });
    }
    let manual = false;
    function fit() {
      manual = false;
      chart
        .panes()
        .forEach((p) =>
          p.priceScale("right").applyOptions({ autoScale: true }),
        );
      range(-0.5, bars.length + 0.5);
    }
    tools.current = {
      fit,
      zoom(factor) {
        manual = true;
        const r = axis.getVisibleLogicalRange();
        if (!r) return;
        const center = (r.from + r.to) / 2,
          half = ((r.to - r.from) * factor) / 2;
        range(center - half, center + half);
      },
      focus(v) {
        manual = true;
        const a = (v.start - bars[0].time) / step,
          b = (v.end - bars[0].time) / step;
        const margin = Math.max(10, (b - a) * 0.2);
        range(a - margin, b + margin);
      },
    };
    function resize() {
      if (!el.clientWidth || !el.clientHeight) return;
      const previous = axis.getVisibleLogicalRange();
      chart.resize(el.clientWidth, el.clientHeight);
      if (manual && previous && previous.to - previous.from < bars.length - 1)
        range(previous.from, previous.to);
      else fit();
    }
    const observer = new ResizeObserver(resize);
    observer.observe(el);
    const raf = requestAnimationFrame(fit);
    const initial = setTimeout(() => {
      if (!manual) fit();
    }, 350);
    return () => {
      clearTimeout(initial);
      cancelAnimationFrame(raf);
      observer.disconnect();
      tools.current = null;
      chart.remove();
    };
  }, [result]);
  return (
    <div
      ref={wrapper}
      className={"bt-window" + (expanded ? " bt-expanded" : "")}
    >
      <div className="bt-legend">
        <strong>Price · {result.frame}</strong>
        <span className="bt-up">▲ Buy</span>
        <span className="bt-down">▼ Sell</span>
        <strong>Equity · {result.unit}</strong>
        <span>Start {money(result.equity[0])}</span>
        <span>UTC · Drag to pan · Hover for fills</span>
        <div className="bt-controls">
          <button
            type="button"
            aria-label="Zoom out"
            onClick={() => tools.current?.zoom(2)}
          >
            −
          </button>
          <button
            type="button"
            aria-label="Zoom in"
            onClick={() => tools.current?.zoom(0.5)}
          >
            +
          </button>
          <button type="button" onClick={() => tools.current?.fit()}>
            Fit all
          </button>
          <button type="button" onClick={() => setExpanded((v) => !v)}>
            {expanded ? "Collapse · Esc" : "Expand"}
          </button>
        </div>
      </div>
      <div className="bt-plot">
        <div ref={host} className="bt-chart" />
        <div ref={tooltip} hidden className="bt-tip" />
      </div>
    </div>
  );
}
function Results({ result, dirty }: { result: Report; dirty: boolean }) {
  const [focus, setFocus] = useState<View>();
  const summary = useRef<HTMLDivElement>(null);
  useEffect(() => {
    summary.current?.scrollIntoView({block: "start"});
  }, [result]);
  const [page, setPage] = useState(0);
  const { trades, returnPct, drawdown, equity, fees } = result;
  const { averageMs, wins } = reportStats(trades);
  return (
    <>
      <div ref={summary} className="bt-grid">
        {Object.entries({
          "Net return": returnPct.toFixed(2) + "%",
          "Max drawdown": drawdown.toFixed(2) + "%",
          "Final equity": money(equity.at(-1)!),
          Fees: money(fees),
          Trades: trades.length,
          "Win rate": trades.length
            ? ((100 * wins) / trades.length).toFixed(1) + "%"
            : "—",
          "Average duration": trades.length ? duration(averageMs) : "—",
        }).map(([name, value]) => (
          <div key={name}>
            {name}
            <strong>{value}</strong>
          </div>
        ))}
      </div>
      <div className="bt-used">
        <b>Saved strategy used</b> · {result.description}
        <br />
        {result.source}
        {dirty && (
          <div className="bt-warning">
            Unsaved editor changes are excluded. This report still uses the
            saved settings above.
          </div>
        )}
      </div>
      <Charts result={result} focus={focus} />
      <h4>Trades · UTC</h4>
      {!trades.length ? (
        <p>No fills across {result.ready} eligible signal bars.</p>
      ) : (
        <>
          <div style={{ overflowX: "auto" }}>
            <table>
              <thead>
                <tr>
                  {[
                    "Side",
                    "Entry",
                    "Exit",
                    "Duration",
                    "Buy",
                    "Sell",
                    "Net P/L",
                    "Exit type",
                    "Chart",
                  ].map((label) => (
                    <th key={label}>{label}</th>
                  ))}
                </tr>
              </thead>
              <tbody>
                {trades.slice(page * 50, page * 50 + 50).map((t, i) => {
                  const fills = executions(t);
                  return (
                    <tr key={i}>
                      <td>{t.side}</td>
                      <td>{utc(t.time)}</td>
                      <td>{utc(t.end)}</td>
                      <td>{duration(t.end - t.time)}</td>
                      <td>{fmt(fills.find((f) => f.buy)!.price)}</td>
                      <td>{fmt(fills.find((f) => !f.buy)!.price)}</td>
                      <td
                        style={{
                          color:
                            t.net < 0 ? "var(--negative)" : "var(--positive)",
                        }}
                      >
                        {Math.abs(t.net) < 0.01 ? fmt(t.net) : money(t.net)}
                      </td>
                      <td>{t.reason}</td>
                      <td>
                        <button
                          className="bt-jump"
                          onClick={() =>
                            setFocus({ start: t.time, end: t.end })
                          }
                        >
                          View ↗
                        </button>
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>
          {trades.length > 50 && (
            <p>
              <button
                className="secondary-button"
                disabled={!page}
                onClick={() => setPage(page - 1)}
              >
                Previous
              </button>{" "}
              {page + 1} / {Math.ceil(trades.length / 50)}{" "}
              <button
                className="secondary-button"
                disabled={(page + 1) * 50 >= trades.length}
                onClick={() => setPage(page + 1)}
              >
                Next
              </button>
            </p>
          )}
        </>
      )}
    </>
  );
}

export function Backtest({ bot, dirty }: { bot: BotConfig; dirty: boolean }) {
  const [result, setResult] = useState<Report>(),
    [error, setError] = useState(""),
    [busy, setBusy] = useState(false);
  const [from, setFrom] = useState(() => date(13)),
    [until, setUntil] = useState(() => date(0));
  const [today, setToday] = useState(() => date(0));
  useEffect(() => {
    const id = setInterval(() => setToday(date(0)), 30000);
    return () => clearInterval(id);
  }, []);
  const [local, setLocal] = useState(false);
  const controller = useRef<AbortController | null>(null);
  useEffect(() => () => controller.current?.abort(), []);
  let config;
  try {
    config = setup(bot);
  } catch (e) {
    return <p className="notice error">Backtest unavailable. {String(e)}</p>;
  }
  const { frame, step, params } = config;
  const description = [
    bot.symbol,
    params.trading_side,
    ...params.rsi_indicators.map(
      (i) =>
        "RSI(" +
        i.period +
        ") " +
        i.timeframe +
        " ≤ " +
        i.oversold +
        " long / ≥ " +
        i.overbought +
        " short",
    ),
    params.hammer_indicators
      .map((i) => "Hammer " + i.timeframe + " ×" + i.multiplier)
      .join(" + ") || "Hammer off",
    params.volume_indicators
      .map((i) => "Volume " + i.timeframe + " ×" + i.multiplier + " vs 20 bars")
      .join(" + ") || "Volume off",
    bot.trade_quantity + " units",
    bot.price_step_percentage + "% step",
    bot.take_profit_percentage +
      "% TP " +
      (params.take_profit_scope === "TRADE" ? "per entry" : "per cycle"),
  ].join(" · ");

  async function run(data: FormData) {
    setBusy(true);
    setError("");
    setResult(undefined);
    const abort = new AbortController();
    controller.current = abort;
    try {
      const { start, end } = replayRange(from, until, step);
      const file = data.get("file") as File | null;
      if (file && file.size > 16000000) throw Error("CSV limit is 16 MB.");
      const input = file
        ? csv(await file.text())
        : await history(
            bot.symbol,
            frame,
            start,
            end,
            AbortSignal.any([abort.signal, AbortSignal.timeout(60000)]),
          );
      const report = replay(
        bot,
        input,
        start,
        end,
        Number(data.get("capital")),
        Number(data.get("fee")),
      );
      setResult({
        ...report,
        frame,
        description,
        unit: bot.symbol.endsWith("USDT") ? "USDT" : "quote currency",
        source: [
          file ? file.name : "Binance spot",
          utc(start) +
            " → " +
            utc(end) +
            " UTC · " +
            (end - start) / step +
            " closed bars",
          data.get("fee") + "% per fill",
          "Next open entry · flatten at end",
        ].join(" · "),
        bars: input.filter((b) => b.time >= start && b.time < end),
        step,
      });
    } catch (e) {
      setError(
        abort.signal.aborted
          ? "Cancelled"
          : (e instanceof Error ? e.message : "Replay failed") +
              (local ? "" : " CSV is available offline."),
      );
    } finally {
      setBusy(false);
    }
  }
  return (
    <details className="bt">
      <summary>
        Backtest · {bot.symbol} · {frame} <small>Simulation only</small>
      </summary>
      <p>
        {description}. Starts flat, even for paused strategies. Unsaved editor
        settings are excluded.
      </p>
      {dirty && (
        <div className="bt-warning">
          Editor has unsaved changes. Replay uses the saved strategy.
        </div>
      )}
      {params.hammer_indicators.length > 0 && (
        <div className="bt-warning">
          Replay evaluates hammer patterns. The current worker blocks all
          entries with hammer filters enabled.
        </div>
      )}
      <form
        onChange={() => {
          setResult(undefined);
          setError("");
        }}
        onSubmit={(e) => {
          e.preventDefault();
          void run(new FormData(e.currentTarget));
        }}
      >
        <div className="bt-controls bt-periods">
          {[7, 14, 30, 90, 365]
            .filter((days) => (days * day) / step <= 30000)
            .map((days) => (
              <button
                type="button"
                disabled={busy}
                key={days}
                aria-pressed={from === date(days - 1) && until === today}
                onClick={() => {
                  setFrom(date(days - 1));
                  setUntil(date(0));
                  setResult(undefined);
                  setError("");
                }}
              >
                {days}D
              </button>
            ))}
          <span>Through today · UTC calendar days · closed candles only</span>
        </div>
        <fieldset disabled={busy} className="bt-grid">
          <label className="field">
            From · UTC
            <input
              type="date"
              name="from"
              required
              max={today}
              value={from}
              onChange={(e) => setFrom(e.target.value)}
            />
          </label>
          <label className="field">
            Through · UTC
            <input
              type="date"
              name="until"
              required
              max={today}
              value={until}
              onChange={(e) => setUntil(e.target.value)}
            />
          </label>
          <label className="field">
            Initial equity
            <input
              type="number"
              required
              step="any"
              min="0.00000001"
              name="capital"
              defaultValue="10000"
            />
          </label>
          <label className="field">
            Fee per fill (%)
            <input
              type="number"
              required
              step="any"
              min="0"
              max="99"
              name="fee"
              defaultValue="0.05"
            />
          </label>
          <label className="field">
            Data source
            <select onChange={(e) => setLocal(e.target.value === "csv")}>
              <option>Binance spot</option>
              <option value="csv">Local CSV</option>
            </select>
          </label>
          {local && (
            <label className="field">
              OHLCV file
              <input required type="file" name="file" accept=".csv,text/csv" />
            </label>
          )}
        </fieldset>
        {local && (
          <p>
            Use {bot.symbol} {frame} candles in ascending order, one per
            interval. Optional header{" "}
            <code>time,open,high,low,close,volume</code>. Open times in Unix
            seconds, milliseconds or ISO UTC ending in Z. Files stay in this
            browser.
          </p>
        )}
        <p>
          Indicators warm up inside the range. Closed bars only, next-open
          entries. TP fills at target on touch, timestamped at candle end.
          Remaining trades close at the final close. Equity and drawdown use bar
          closes. No funding, slippage, margin limits or liquidation. Spot
          prices may differ from futures.
        </p>
        <button disabled={busy} className="primary-button">
          {busy ? "Loading history…" : "Run backtest"}
        </button>
        {busy && (
          <button
            type="button"
            className="secondary-button"
            onClick={() => controller.current?.abort()}
          >
            Cancel
          </button>
        )}
      </form>
      {error && (
        <p role="alert" className="notice error">
          {error}
        </p>
      )}
      {result && <Results result={result} dirty={dirty} />}
    </details>
  );
}
