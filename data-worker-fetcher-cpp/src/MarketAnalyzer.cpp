#include "MarketAnalyzer.h"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <iostream>
#include <numeric>
#include <curl/curl.h>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

size_t MarketAnalyzer::WriteCallback(void *contents, size_t size, size_t nmemb, void *userp) {
    ((std::string*)userp)->append((char*)contents, size * nmemb);
    return size * nmemb;
}

bool MarketAnalyzer::fetchClosingPrices(const std::string& symbol, const std::string& timeframe, int limit, std::vector<double>& closes_out) {
    CURL* curl = curl_easy_init();
    if (!curl) return false;
    std::string readBuffer;
    const std::string endpoint = "https://api.binance.com/api/v3/klines?symbol=" + symbol +
                                 "&interval=" + timeframe + "&limit=" + std::to_string(limit);
    curl_easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &readBuffer);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
    const CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    curl_easy_cleanup(curl);
    if (res != CURLE_OK || httpCode != 200) return false;
    try {
        const auto klines = json::parse(readBuffer);
        if (!klines.is_array()) return false;
        closes_out.clear();
        for (const auto& kline : klines) {
            if (kline.is_array() && kline.size() > 4) closes_out.push_back(std::stod(kline[4].get<std::string>()));
        }
        return true;
    } catch (const std::exception& e) {
        std::cerr << "ERROR JSON parse error on klines for " << symbol << ": " << e.what() << std::endl;
        return false;
    }
}

std::optional<bool> MarketAnalyzer::fetchVolumeSurge(const std::string& symbol, const std::string& timeframe, double surge_multiplier) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        std::cerr << "[VOLUME] Could not initialize Binance request for "
                  << symbol << " " << timeframe << "." << std::endl;
        return std::nullopt;
    }
    std::string buffer;
    const std::string endpoint = "https://api.binance.com/api/v3/klines?symbol=" + symbol + "&interval=" + timeframe + "&limit=22";
    curl_easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buffer);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
    const CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    curl_easy_cleanup(curl);
    if (res != CURLE_OK || httpCode != 200) {
        std::cerr << "[VOLUME] Binance request failed for " << symbol << " " << timeframe
                  << " (HTTP " << httpCode;
        if (res != CURLE_OK) std::cerr << ", " << curl_easy_strerror(res);
        std::cerr << ")." << std::endl;
        return std::nullopt;
    }
    try {
        const auto klines = json::parse(buffer);
        if (!klines.is_array() || klines.size() != 22) {
            std::cerr << "[VOLUME] Expected 22 Binance candles for " << symbol << " "
                      << timeframe << ", received "
                      << (klines.is_array() ? klines.size() : 0) << "." << std::endl;
            return std::nullopt;
        }
        std::vector<double> volumes;
        for (const auto& kline : klines) {
            if (!kline.is_array() || kline.size() <= 5 || !kline[5].is_string()) {
                std::cerr << "[VOLUME] Malformed Binance candle for " << symbol << " "
                          << timeframe << "." << std::endl;
                return std::nullopt;
            }
            const std::string volumeText = kline[5].get<std::string>();
            std::size_t parsedLength = 0;
            const double volume = std::stod(volumeText, &parsedLength);
            if (parsedLength != volumeText.size() || !std::isfinite(volume) || volume < 0.0) {
                std::cerr << "[VOLUME] Invalid candle volume for " << symbol << " "
                          << timeframe << "." << std::endl;
                return std::nullopt;
            }
            volumes.push_back(volume);
        }
        const auto completedCandle = volumes.end() - 2;
        const auto baselineStart = completedCandle - 20;
        const double average = std::accumulate(baselineStart, completedCandle, 0.0) / 20.0;
        const double ratio = average > 0.0 ? *completedCandle / average : 0.0;
        const bool passed = volumeSurge(*completedCandle, average, surge_multiplier);
        std::cout << "[VOLUME CHECK] " << symbol << " " << timeframe
                  << " completed=" << *completedCandle
                  << " avg20=" << average << " ratio=" << ratio
                  << "x required=" << surge_multiplier << "x -> "
                  << (passed ? "passed" : "failed") << std::endl;
        return passed;
    } catch (const std::exception& e) {
        std::cerr << "[VOLUME] Could not parse Binance data for " << symbol << " "
                  << timeframe << ": " << e.what() << std::endl;
        return std::nullopt;
    }
}

double MarketAnalyzer::calculateWildersRSI(const std::vector<double>& closes, int period) {
    if (closes.size() <= static_cast<size_t>(period)) {
        return -1.0; //not enough history data
    }

    double gain_sum = 0.0;
    double loss_sum = 0.0;

    for (int i = 1; i <= period; ++i) {
        double change = closes[i] - closes[i - 1];
        if (change > 0) {
            gain_sum += change;
        } else {
            loss_sum -= change; // Make positive
        }
    }

    double avg_gain = gain_sum / period;
    double avg_loss = loss_sum / period;

    for (size_t i = period + 1; i < closes.size(); ++i) {
        double change = closes[i] - closes[i - 1];
        double current_gain = (change > 0) ? change : 0.0;
        double current_loss = (change < 0) ? -change : 0.0;

        avg_gain = (avg_gain * (period - 1) + current_gain) / period;
        avg_loss = (avg_loss * (period - 1) + current_loss) / period;
    }

    if (avg_loss == 0.0) {
        return 100.0;
    }

    double rs = avg_gain / avg_loss;
    return 100.0 - (100.0 / (1.0 + rs));
}

bool MarketAnalyzer::hammerPattern(double open, double high, double low, double close, bool side, double multiplier) {
    if (!std::isfinite(open) || !std::isfinite(high) || !std::isfinite(low) ||
        !std::isfinite(close) || !std::isfinite(multiplier) || multiplier <= 0.0 ||
        high <= low || open < low || open > high || close < low || close > high) {
        return false;
    }

    double body = std::abs(open - close);
    double upperShadow = high - std::max(open, close);
    double lowerShadow = std::min(open, close) - low;

    if (body <= 0.0) return false;

    if (side) {
        return lowerShadow > upperShadow && lowerShadow >= multiplier * body;
    }

    return upperShadow > lowerShadow && upperShadow >= multiplier * body;
}

bool MarketAnalyzer::volumeSurge(double currentVolume, double averageVolume, double surgeMultiplier) {
    if (!std::isfinite(currentVolume) || !std::isfinite(averageVolume) ||
        !std::isfinite(surgeMultiplier) || currentVolume < 0.0 ||
        averageVolume <= 0.0 || surgeMultiplier <= 0.0) {
        return false;
    }
    return currentVolume >= (averageVolume * surgeMultiplier);
}

bool MarketAnalyzer::isCandleReady(const std::string& indicatorKey, long long candleOpenTimeMs,
                                   int thresholdSeconds) const {
    long long currentTimestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();

    long long elapsedMs = currentTimestampMs - candleOpenTimeMs;
    long long thresholdMs = thresholdSeconds * 1000LL;

    const auto previous = lastAttemptedCandleOpen.find(indicatorKey);
    return elapsedMs >= thresholdMs &&
           (previous == lastAttemptedCandleOpen.end() || candleOpenTimeMs > previous->second);
}

void MarketAnalyzer::markCandleSignalAttempted(const std::string& indicatorKey,
                                               long long candleOpenTimeMs) {
    const auto previous = lastAttemptedCandleOpen.find(indicatorKey);
    if (previous == lastAttemptedCandleOpen.end() || candleOpenTimeMs > previous->second) {
        lastAttemptedCandleOpen[indicatorKey] = candleOpenTimeMs;
    }
}