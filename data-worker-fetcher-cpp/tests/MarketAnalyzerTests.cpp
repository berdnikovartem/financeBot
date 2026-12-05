#include "MarketAnalyzer.h"

#include <chrono>
#include <iostream>
#include <string>

int main() {
    MarketAnalyzer analyzer;
    bool passed = true;
    const auto verify = [&passed](bool condition, const std::string& description) {
        if (!condition) {
            std::cerr << "FAIL: " << description << std::endl;
            passed = false;
        }
    };

    const double hammerOpen = 10.4;
    const double hammerHigh = 10.85;
    const double hammerLow = 8.0;
    const double hammerClose = 10.8;
    verify(analyzer.hammerPattern(hammerOpen, hammerHigh, hammerLow, hammerClose, true, 1.5),
           "classic lower-wick hammer passes");
    verify(!analyzer.hammerPattern(hammerOpen, hammerHigh, hammerLow, hammerClose, false, 1.5),
           "a bullish hammer does not also pass as a shooting star");
    verify(!analyzer.hammerPattern(hammerOpen, hammerHigh, hammerLow, hammerClose, true, 10.0),
           "the configured wick/body multiplier is enforced");
    verify(analyzer.hammerPattern(10.0, 12.5, 8.0, 11.0, true, 1.5),
           "a dominant lower wick passes without classic body-position or opposite-wick caps");

    const double starOpen = 10.4;
    const double starHigh = 13.0;
    const double starLow = 9.95;
    const double starClose = 10.0;
    verify(analyzer.hammerPattern(starOpen, starHigh, starLow, starClose, false, 1.5),
           "classic upper-wick shooting star passes");
    verify(!analyzer.hammerPattern(starOpen, starHigh, starLow, starClose, true, 1.5),
           "a shooting star does not also pass as a bullish hammer");
    verify(analyzer.hammerPattern(11.0, 13.0, 8.5, 10.0, false, 1.5),
           "a dominant upper wick passes without classic body-position or opposite-wick caps");
    verify(!analyzer.hammerPattern(10.0, 11.0, 9.0, 10.0, true, 0.1),
           "a zero-body candle is not classified as a hammer");
    verify(!analyzer.hammerPattern(10.0, 9.0, 9.5, 9.8, true, 1.0),
           "invalid OHLC values are rejected");

    verify(analyzer.volumeSurge(0.1, 1.0, 0.1),
           "a 0.1 volume multiplier passes when candle volume is 10% of the baseline");
    verify(!analyzer.volumeSurge(0.099, 1.0, 0.1),
           "a 0.1 volume multiplier fails below 10% of the baseline");
    verify(!analyzer.volumeSurge(1.0, 1.0, 0.0),
           "invalid zero volume multipliers are rejected");

    const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    const std::string indicatorKey = "strategy:hammer:5m:0";
    const long long candleOpenMs = nowMs - 60'000;
    verify(analyzer.isCandleReady(indicatorKey, candleOpenMs, 30),
           "an elapsed, unattempted candle is ready");
    verify(analyzer.isCandleReady(indicatorKey, candleOpenMs, 30),
           "the candle remains ready while entry conditions are not yet aligned");
    analyzer.markCandleSignalAttempted(indicatorKey, candleOpenMs);
    verify(!analyzer.isCandleReady(indicatorKey, candleOpenMs, 30),
           "an attempted candle cannot trigger twice");
    verify(analyzer.isCandleReady(indicatorKey, candleOpenMs + 15'000, 30),
           "a new completed candle becomes eligible");

    return passed ? 0 : 1;
}
