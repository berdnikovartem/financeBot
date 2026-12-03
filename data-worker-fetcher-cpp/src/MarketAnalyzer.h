#pragma once
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class MarketAnalyzer {
private:
    static size_t WriteCallback(void* contents, size_t size, size_t nmemb, void* userp);

    std::unordered_map<std::string, long long> lastSignaledCandleOpen;

public:
    MarketAnalyzer() = default;

    //method to get closing prices out of BINANCE exchange
    bool fetchClosingPrices(const std::string& symbol, const std::string& timeframe, int limit, std::vector<double>& closes_out);
    std::optional<bool> fetchVolumeSurge(const std::string& symbol, const std::string& timeframe, double surge_multiplier);

    //method to calculate the RSI
    double calculateWildersRSI(const std::vector<double>& closes, int period);

    // Hammer pattern recognition (supports bullish bottom hammer or bearish shooting star)
    bool hammerPattern(double open, double high, double low, double close, bool side, double multiplier = 1.5);

    // Volume surge recognition
    bool volumeSurge(double currentVolume, double averageVolume, double surgeMultiplier = 1.5);

    // Intra-candle time check: returns true if 'thresholdSeconds' have elapsed since the candle started,
    // and ensures it only triggers once per unique candle.
    bool sufficientTimePass(const std::string& indicatorKey, long long candleOpenTimeMs, int thresholdSeconds);
};