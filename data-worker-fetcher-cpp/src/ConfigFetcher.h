#pragma once
#include "ActivePositionEntry.h"
#include "ActiveTakeProfitOrder.h"
#include <string>
#include <vector>

struct IndicatorStatus {
    std::string type;
    std::string label;
    std::string timeframe;
    bool evaluated = false;
    bool long_passed = false;
    bool short_passed = false;
};

struct RsiConfig {
    int period = 14;
    double overbought = 70.0;
    double oversold = 30.0;
    std::string timeframe = "1h";
};
struct PatternConfig { std::string timeframe = "1h"; double multiplier = 1.5; };

struct BotParams { //basic values
    std::string symbol;
    std::string exchange = "BITUNIX";
    bool active = false;
    std::vector<RsiConfig> rsi_indicators;
    std::vector<PatternConfig> hammer_indicators;
    std::vector<PatternConfig> volume_indicators;
    std::string hammer_timeframe = "1h";

    double price_step_percentage = 0.0;

    // Legacy single-RSI fields retained for compatibility with existing callers.
    int rsi_period = 14;
    double rsi_overbought = 70.0;
    double rsi_oversold = 30.0;
    std::string timeframe = "1h";
    double take_profit_pct = 0.05;
    std::string take_profit_scope = "CYCLE";
    std::string trading_side = "BOTH";
    double trade_quantity = 0.001;
    double last_long_entry_price = 0.0;
    double last_short_entry_price = 0.0;
    double long_average_entry_price = 0.0;
    double short_average_entry_price = 0.0;
    int long_trade_count = 0;
    int short_trade_count = 0;
    std::vector<double> long_entry_prices;
    std::vector<double> short_entry_prices;
    std::vector<int> long_entry_sequences;
    std::vector<int> short_entry_sequences;
    std::vector<int> long_tp_filled_entry_sequences;
    std::vector<int> short_tp_filled_entry_sequences;
};

struct WorkerSession {
    std::string email;
    std::string api_key;
    std::string api_secret;
    std::string pionex_api_key;
    std::string pionex_api_secret;
    std::vector<BotParams> configs;
};

class ConfigFetcher {
private:
    std::string api_base_url;

    static size_t WriteCallback(void* contents, size_t size, size_t nmemb, void* userp);
public:
    explicit ConfigFetcher(std::string url);

    bool fetchConfig(const std::string& symbol, BotParams& config_out); //will give back true if http request is succesful

    bool fetchActiveConfigs(std::vector<BotParams>& configs_out);
    bool fetchWorkerSessions(std::vector<WorkerSession>& sessions_out);
    bool persistCycleState(const std::string& email, const std::string& symbol,
                           double longLastEntryPrice, int longTradeCount,
                           double shortLastEntryPrice, int shortTradeCount,
                           double longAverageEntryPrice, double shortAverageEntryPrice,
                           const std::vector<double>& longEntryPrices,
                           const std::vector<double>& shortEntryPrices,
                           const std::vector<int>& longEntrySequences,
                           const std::vector<int>& shortEntrySequences,
                           const std::vector<int>& longTpFilledEntrySequences,
                           const std::vector<int>& shortTpFilledEntrySequences);
    bool persistIndicatorState(const std::string& email, const std::string& symbol,
                               const std::vector<IndicatorStatus>& statuses);
    bool persistSyncHealth(const std::string& email, const std::string& symbol,
                           bool positionsAvailable, int longPositionCount,
                           int shortPositionCount, bool ordersAvailable,
                           int pendingOrderCount,
                           const std::vector<ActiveTakeProfitOrder>& activeTakeProfitOrders,
                           const std::vector<ActivePositionEntry>& activePositionEntries);
};