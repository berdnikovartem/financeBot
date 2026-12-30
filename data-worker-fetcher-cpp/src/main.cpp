#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <functional>
#include <curl/curl.h>
#include <pqxx/pqxx>
#include <nlohmann/json.hpp>
#include <cstdlib>
#include "ConfigFetcher.h"
#include "MarketAnalyzer.h"
#include "Bitunix.h"
#include "Pionex.h"
#include "TradingExchange.h"
#include "TradeEntryState.h"
#include <memory>

size_t TelegramWriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    ((std::string*)userp)->append((char*)contents, size * nmemb);
    return size * nmemb;
}

std::string fetchUrl(const std::string& url) {
    CURL* curl = curl_easy_init();
    std::string readBuffer;
    if (!curl) return "";

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, TelegramWriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &readBuffer);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);

    CURLcode res = curl_easy_perform(curl);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        return "";
    }
    return readBuffer;
}

void sendTelegramAlert(const std::string& rawMessage) {
    const char* tokenEnv = std::getenv("TELEGRAM_BOT_TOKEN");
    const char* chatIdEnv = std::getenv("MY_CHAT_ID");

    if (!tokenEnv || !chatIdEnv) {
        std::cout << "[Telegram] Error: Missing TELEGRAM_BOT_TOKEN or MY_CHAT_ID environment variables!\n";
        return;
    }

    CURL* curl = curl_easy_init();
    if (!curl) return;

    // Safely encode spaces, colons, and mathematical symbols for URL transmission
    char* encoded = curl_easy_escape(curl, rawMessage.c_str(), static_cast<int>(rawMessage.length()));
    std::string safeMessage = encoded ? encoded : "";
    curl_free(encoded);
    curl_easy_cleanup(curl);

    std::string botToken(tokenEnv);
    std::string chatId(chatIdEnv);
    std::string url = "https://api.telegram.org/bot" + botToken +
                      "/sendMessage?chat_id=" + chatId + "&text=" + safeMessage;

    std::cout << "[Telegram] Sending alert...\n";
    std::string response = fetchUrl(url);
    std::cout << "[Telegram Response]: " << response << std::endl;
}

struct PositionState {
    double quantity = 0.0;
    double average_entry_price = 0.0;
    double last_entry_price = 0.0;
    int entry_count = 0;
    std::vector<double> entry_prices;
    std::vector<int> entry_sequences;
    std::vector<int> tp_filled_entry_sequences;
    std::unordered_set<int> checked_tp_sequences;
};

struct HammerCandleGate {
    std::string indicator_key;
    long long candle_open_time_ms;
    int threshold_seconds;
};

using PositionBook = std::unordered_map<std::string, PositionState>;

bool persistCycleState(ConfigFetcher& configFetcher, const std::string& email,
                       const std::string& symbol, const PositionBook& positions) {
    const auto longPosition = positions.find(email + ":" + symbol + ":LONG");
    const auto shortPosition = positions.find(email + ":" + symbol + ":SHORT");
    const PositionState empty;
    const PositionState& longState = longPosition == positions.end() ? empty : longPosition->second;
    const PositionState& shortState = shortPosition == positions.end() ? empty : shortPosition->second;
    return configFetcher.persistCycleState(email, symbol,
                                           longState.last_entry_price, longState.entry_count,
                                           shortState.last_entry_price, shortState.entry_count,
                                           longState.average_entry_price, shortState.average_entry_price,
                                           longState.entry_prices, shortState.entry_prices,
                                           longState.entry_sequences, shortState.entry_sequences,
                                           longState.tp_filled_entry_sequences,
                                           shortState.tp_filled_entry_sequences);
}

void persistSyncHealth(ConfigFetcher& configFetcher, const std::string& email,
                       const std::string& symbol, bool positionsAvailable,
                       int longPositionCount, int shortPositionCount,
                       bool ordersAvailable, int pendingOrderCount,
                       const std::vector<ActiveTakeProfitOrder>& activeTakeProfitOrders,
                       const std::vector<ActivePositionEntry>& activePositionEntries = {}) {
    if (!configFetcher.persistSyncHealth(email, symbol, positionsAvailable,
                                         longPositionCount, shortPositionCount,
                                         ordersAvailable, pendingOrderCount,
                                         activeTakeProfitOrders, activePositionEntries)) {
        std::cerr << " [WORKER STATE] Could not sync exchange health for "
                  << symbol << "." << std::endl;
    }
}

void restoreEntrySequences(PositionState& state, const std::vector<int>& savedSequences) {
    state.entry_sequences = savedSequences;
    if (state.entry_sequences.size() != state.entry_prices.size()) {
        state.entry_sequences.assign(state.entry_prices.size(), 0);
        if (state.entry_count == static_cast<int>(state.entry_prices.size())) {
            for (std::size_t index = 0; index < state.entry_sequences.size(); ++index) {
                state.entry_sequences[index] = static_cast<int>(index + 1);
            }
        }
    }
    state.checked_tp_sequences.insert(state.tp_filled_entry_sequences.begin(),
                                      state.tp_filled_entry_sequences.end());
    state.last_entry_price = latestUnfilledEntryPrice(
            state.entry_prices, state.entry_sequences, state.tp_filled_entry_sequences);
}

bool executeOrderAndNotify(TradingExchange& exchange, const std::string& session_email,
                           const BotParams& bot, const std::string& side,
                           const std::string& signal_type, double rsi, double close_price,
                           PositionBook& positions, ConfigFetcher& configFetcher,
                           const std::function<void()>& onOrderAttempt) {
    if (bot.trading_side != "BOTH" && bot.trading_side != "LONG" && bot.trading_side != "SHORT") {
        std::cerr << " [ERROR] Invalid trading_side for " << bot.symbol
                  << "; refusing entry because allowed side is unknown." << std::endl;
        return false;
    }
    if ((side == "BUY" && bot.trading_side == "SHORT") ||
        (side == "SELL" && bot.trading_side == "LONG")) {
        std::cout << " [DIRECTION FILTER] " << side << " signal ignored for " << bot.symbol
                  << "; strategy is configured for " << bot.trading_side << " only." << std::endl;
        return false;
    }
    if (side != "BUY" && side != "SELL") {
        std::cerr << " [ERROR] Invalid entry direction for " << bot.symbol << std::endl;
        return false;
    }
    std::cout << " [TRADE EXECUTION] Initiating " << side << " order for " << bot.symbol
              << " | Price: " << close_price << std::endl;

    // Define order properties for futures trading
    std::string order_side = side; // "BUY" or "SELL"
    std::string position_side = (side == "BUY") ? "LONG" : "SHORT";
    double quantity = bot.trade_quantity;
    if (!std::isfinite(bot.price_step_percentage) ||
        bot.price_step_percentage < 0.0 || bot.price_step_percentage > 100.0) {
        std::cerr << " [ERROR] Invalid step distance for " << bot.symbol << ": "
                  << bot.price_step_percentage << "%" << std::endl;
        return false;
    }
    const std::string key = session_email + ":" + bot.symbol + ":" + position_side;
    auto& position = positions[key];
    if (bot.price_step_percentage > 0.0 && position.last_entry_price > 0.0) {
        const double step_fraction = bot.price_step_percentage / 100.0;
        const double trigger_price = position_side == "LONG"
                ? position.last_entry_price * (1.0 - step_fraction)
                : position.last_entry_price * (1.0 + step_fraction);
        const bool step_reached = position_side == "LONG"
                ? close_price <= trigger_price
                : close_price >= trigger_price;
        if (!step_reached) {
            std::cout << " [STEP DISTANCE] " << position_side << " add blocked for " << bot.symbol
                      << " | configured: " << bot.price_step_percentage << "%"
                      << " | last entry: " << position.last_entry_price
                      << " | next trigger: " << trigger_price
                      << " | current: " << close_price << std::endl;
            return false;
        }
    }
    if (quantity <= 0.0 || close_price <= 0.0 || bot.take_profit_pct <= 0.0) {
        std::cerr << " [ERROR] Invalid trade quantity or entry price for " << bot.symbol << std::endl;
        return false;
    }

    const bool take_profit_per_trade = bot.take_profit_scope == "TRADE";
    onOrderAttempt();
    int exchange_entry_sequence = position.entry_count + 1;
    double executed_quantity = quantity;
    double executed_price = close_price;
    const bool success = exchange.placeOrder(bot.symbol, order_side, position_side, "OPEN",
                                             quantity, position.entry_count + 1, close_price,
                                             &exchange_entry_sequence,
                                             &executed_quantity, &executed_price);

    if (success) {
        if (!std::isfinite(executed_quantity) || executed_quantity <= 0.0 ||
            !std::isfinite(executed_price) || executed_price <= 0.0) {
            std::cerr << " [ERROR] Exchange accepted an entry without a verifiable fill for "
                      << bot.symbol << "; position state was not advanced." << std::endl;
            return false;
        }
        const double new_quantity = position.quantity + executed_quantity;
        const double average_entry_price =
                ((position.average_entry_price * position.quantity) +
                 (executed_price * executed_quantity)) / new_quantity;
        const double take_profit_basis = take_profit_per_trade ? executed_price : average_entry_price;
        const double target_price = position_side == "LONG"
                ? take_profit_basis * (1.0 + bot.take_profit_pct)
                : take_profit_basis * (1.0 - bot.take_profit_pct);
        std::cout << " [SUCCESS] " << position_side << " position created for " << bot.symbol << std::endl;
        std::string alert = " POSITION OPENED [" + position_side + "]\n" +
                            "Symbol: " + bot.symbol + "\n" +
                            "Trigger: " + signal_type + "\n" +
                            "Entry Price: $" + std::to_string(executed_price) + "\n" +
                            "RSI: " + std::to_string(rsi);
        position.average_entry_price = average_entry_price;
        position.quantity = new_quantity;
        position.last_entry_price = executed_price;
        ++position.entry_count;
        position.entry_prices.push_back(executed_price);
        if (position.entry_sequences.size() + 1 != position.entry_prices.size()) {
            position.entry_sequences.assign(position.entry_prices.size() - 1, 0);
        }
        position.entry_sequences.push_back(exchange_entry_sequence);
        if (!persistCycleState(configFetcher, session_email, bot.symbol, positions)) {
            std::cerr << " [WORKER STATE] Trade opened but cycle progress was not persisted for "
                      << bot.symbol << "." << std::endl;
        }
        if (take_profit_per_trade) {
            std::vector<BitunixPosition> open_positions;
            const auto openPositionFound = exchange.getPendingPositions(bot.symbol, open_positions)
                    ? std::find_if(open_positions.begin(), open_positions.end(),
                                   [&position_side](const BitunixPosition& openPosition) {
                                       return openPosition.side == position_side;
                                   })
                    : open_positions.end();
            if (openPositionFound == open_positions.end() ||
                !exchange.placeTradeTakeProfitLimit(bot.symbol, *openPositionFound, executed_quantity,
                                                    target_price, position.entry_count)) {
                std::cerr << " [TP ERROR] Entry opened but standalone LIMIT take-profit could not be "
                          << "confirmed for " << bot.symbol << " " << position_side << "." << std::endl;
                alert += "\nWARNING: standalone LIMIT take-profit placement was not confirmed.";
            }
        } else {
            std::vector<BitunixPosition> open_positions;
            if (!exchange.getPendingPositions(bot.symbol, open_positions) ||
                !exchange.reconcileCycleTakeProfits(bot.symbol, open_positions, bot.take_profit_pct)) {
                std::cerr << " [TP SYNC] Cycle limit TP could not be immediately reconciled for "
                          << bot.symbol << "; worker will retry during its next scan." << std::endl;
            }
        }
        sendTelegramAlert(alert);
        return true;
    } else {
        std::cerr << " [ERROR] Failed to execute " << position_side << " position on exchange!" << std::endl;
        sendTelegramAlert(" EXECUTION FAILED\nFailed to open " + position_side + " position on " + bot.symbol);
        return false;
    }
}

int main() {
    std::cout << "[INFO] Starting Autonomous Database-Driven C++ Crypto Worker..." << std::endl;

    const char* apiBaseUrl = std::getenv("API_BASE_URL");
    const char* workerToken = std::getenv("APP_WORKER_SERVICE_TOKEN");
    if (!apiBaseUrl || std::string(apiBaseUrl).empty()) {
        std::cerr << "[ERROR] API_BASE_URL must be configured." << std::endl;
        return EXIT_FAILURE;
    }
    if (!workerToken || std::string(workerToken).empty()) {
        std::cerr << "[ERROR] APP_WORKER_SERVICE_TOKEN must be configured." << std::endl;
        return EXIT_FAILURE;
    }

    ConfigFetcher config_fetcher(apiBaseUrl);
    MarketAnalyzer market_analyzer;
    std::vector<WorkerSession> sessions;
    PositionBook positions;
    std::unordered_set<std::string> restored_position_keys;

    // Startup retry loop: Wait for Java API & Database readiness
    while (!config_fetcher.fetchWorkerSessions(sessions) || sessions.empty()) {
        std::cout << "[INFO] Waiting for active trading pairs from database..." << std::endl;
        std::this_thread::sleep_for(std::chrono::seconds(3));
    }

    std::cout << "[INFO] Initial sync complete. Tracking " << sessions.size() << " user session(s)." << std::endl;

    // Main continuous autonomous loop
    while (true) {
        std::cout << "\n----------------------------------------" << std::endl;
        std::cout << "[INFO] Polling database for latest active configurations..." << std::endl;

        if (config_fetcher.fetchWorkerSessions(sessions)) {
            size_t market_count = 0;
            std::unordered_set<std::string> active_strategy_keys;
            for (const auto& session : sessions) market_count += session.configs.size();
            std::cout << "[INFO] Tracked markets count: " << market_count
                      << " across " << sessions.size() << " user session(s)" << std::endl;

            for (const auto& session : sessions) {
                for (const auto& bot : session.configs) {
                std::unique_ptr<TradingExchange> exchange;
                if (bot.exchange == "BITUNIX") {
                    if (session.api_key.empty() || session.api_secret.empty()) {
                        std::cerr << "[WORKER CONFIG] Missing Bitunix credentials for "
                                  << bot.symbol << "; skipping." << std::endl;
                        continue;
                    }
                    exchange = std::make_unique<BitunixExchange>(session.api_key, session.api_secret);
                } else if (bot.exchange == "PIONEX") {
                    if (session.pionex_api_key.empty() || session.pionex_api_secret.empty()) {
                        std::cerr << "[WORKER CONFIG] Missing Pionex credentials for "
                                  << bot.symbol << "; skipping." << std::endl;
                        continue;
                    }
                    if (bot.trading_side != "LONG") {
                        std::cerr << "[WORKER CONFIG] Pionex spot strategy " << bot.symbol
                                  << " must be LONG-only; skipping all trading actions." << std::endl;
                        continue;
                    }
                    if (!PionexExchange::isSupportedSymbol(bot.symbol)) {
                        std::cerr << "[WORKER CONFIG] Unsupported Pionex spot symbol "
                                  << bot.symbol << "; skipping." << std::endl;
                        continue;
                    }
                    exchange = std::make_unique<PionexExchange>(
                            session.pionex_api_key, session.pionex_api_secret,
                            session.email, bot.symbol);
                } else {
                    std::cerr << "[WORKER CONFIG] Unsupported exchange " << bot.exchange
                              << " for " << bot.symbol << "; refusing to trade." << std::endl;
                    continue;
                }
                TradingExchange& active_exchange = *exchange;
                const std::string strategy_key = session.email + ":" + bot.symbol;
                active_strategy_keys.insert(strategy_key);
                const std::string long_key = strategy_key + ":LONG";
                const std::string short_key = strategy_key + ":SHORT";
                if (restored_position_keys.insert(long_key).second) {
                    auto& state = positions[long_key];
                    if (bot.long_trade_count > 0) {
                        state.last_entry_price = bot.last_long_entry_price;
                        state.entry_count = bot.long_trade_count;
                        state.average_entry_price = bot.long_average_entry_price;
                        state.entry_prices = bot.long_entry_prices;
                        if (state.entry_prices.empty() && bot.last_long_entry_price > 0.0) {
                            state.entry_prices.push_back(bot.last_long_entry_price);
                        }
                        state.tp_filled_entry_sequences = bot.long_tp_filled_entry_sequences;
                        restoreEntrySequences(state, bot.long_entry_sequences);
                    }
                }
                if (restored_position_keys.insert(short_key).second) {
                    auto& state = positions[short_key];
                    if (bot.short_trade_count > 0) {
                        state.last_entry_price = bot.last_short_entry_price;
                        state.entry_count = bot.short_trade_count;
                        state.average_entry_price = bot.short_average_entry_price;
                        state.entry_prices = bot.short_entry_prices;
                        if (state.entry_prices.empty() && bot.last_short_entry_price > 0.0) {
                            state.entry_prices.push_back(bot.last_short_entry_price);
                        }
                        state.tp_filled_entry_sequences = bot.short_tp_filled_entry_sequences;
                        restoreEntrySequences(state, bot.short_entry_sequences);
                    }
                }
                std::cout << "\n[SCAN] Evaluating " << bot.symbol
                          << " | RSI indicators: " << bot.rsi_indicators.size()
                          << " | Hammer indicators: " << bot.hammer_indicators.size()
                          << " | Volume indicators: " << bot.volume_indicators.size()
                          << " | Trading side: " << bot.trading_side
                          << " | TP mode: "
                          << (bot.take_profit_scope == "CYCLE" ? "DCA (full cycle)"
                              : bot.take_profit_scope == "TRADE" ? "Grid (per entry)" : "INVALID")
                          << " | Step distance: " << bot.price_step_percentage << "%" << std::endl;

                std::vector<BitunixPosition> open_positions;
                if (!active_exchange.getPendingPositions(bot.symbol, open_positions)) {
                    int pending_order_count = 0;
                    std::vector<ActiveTakeProfitOrder> active_take_profit_orders;
                    const bool orders_available = active_exchange.getPendingBotTakeProfitOrders(
                            bot.symbol, active_take_profit_orders, pending_order_count);
                    persistSyncHealth(config_fetcher, session.email, bot.symbol, false,
                                      0, 0, orders_available, pending_order_count,
                                      active_take_profit_orders);
                    std::cerr << " [POSITION MONITOR] Could not verify " << bot.symbol
                              << "; skipping this scan to avoid duplicating an unknown open position."
                              << std::endl;
                    continue;
                }

                bool has_long_position = false;
                bool has_short_position = false;
                bool cycle_state_changed = false;
                bool trade_tp_sync_available = true;
                for (const auto& open_position : open_positions) {
                    const std::string position_key = strategy_key + ":" + open_position.side;
                    auto& position = positions[position_key];
                    position.quantity = open_position.quantity;
                    if (std::abs(position.average_entry_price - open_position.average_open_price) > 1e-10) {
                        position.average_entry_price = open_position.average_open_price;
                        cycle_state_changed = true;
                    }
                    if (position.last_entry_price <= 0.0 &&
                        (position.entry_count <= 0 || position.entry_prices.empty())) {
                        position.last_entry_price = open_position.average_open_price;
                        if (position.entry_count <= 0) position.entry_count = 1;
                        if (position.entry_prices.empty()) {
                            position.entry_prices.push_back(open_position.average_open_price);
                            position.entry_sequences.push_back(0);
                        }
                        cycle_state_changed = true;
                    }
                    if (bot.exchange == "PIONEX") {
                        std::vector<PositionEntryFill> exchange_fills;
                        if (!active_exchange.getPositionEntryFills(
                                    bot.symbol, open_position, position.entry_sequences,
                                    exchange_fills) || exchange_fills.empty()) {
                            trade_tp_sync_available = false;
                            std::cerr << " [PIONEX ENTRY SYNC] Could not restore bot-owned spot entry "
                                      << "fills for " << bot.symbol << "; deferring new entries."
                                      << std::endl;
                        } else {
                            std::vector<double> synced_prices;
                            std::vector<int> synced_sequences;
                            synced_prices.reserve(exchange_fills.size());
                            synced_sequences.reserve(exchange_fills.size());
                            for (const auto& fill : exchange_fills) {
                                synced_prices.push_back(fill.price);
                                synced_sequences.push_back(fill.entry_sequence);
                            }
                            if (synced_sequences != position.entry_sequences ||
                                synced_prices != position.entry_prices ||
                                position.entry_count != static_cast<int>(exchange_fills.size())) {
                                position.entry_sequences = std::move(synced_sequences);
                                position.entry_prices = std::move(synced_prices);
                                position.entry_count = static_cast<int>(exchange_fills.size());
                                position.tp_filled_entry_sequences.clear();
                                position.checked_tp_sequences.clear();
                                cycle_state_changed = true;
                            }
                            if (bot.take_profit_scope == "TRADE") {
                                std::vector<int> filledSequences;
                                if (active_exchange.getFilledTradeTakeProfitSequences(
                                            bot.symbol, open_position, position.entry_sequences,
                                            position.checked_tp_sequences, filledSequences)) {
                                    for (const int sequence : filledSequences) {
                                        if (std::find(position.tp_filled_entry_sequences.begin(),
                                                      position.tp_filled_entry_sequences.end(), sequence) ==
                                            position.tp_filled_entry_sequences.end()) {
                                            position.tp_filled_entry_sequences.push_back(sequence);
                                            cycle_state_changed = true;
                                        }
                                    }
                                    position.last_entry_price = latestUnfilledEntryPrice(
                                            position.entry_prices, position.entry_sequences,
                                            position.tp_filled_entry_sequences);
                                } else {
                                    trade_tp_sync_available = false;
                                }
                            } else if (!position.entry_prices.empty() &&
                                       std::abs(position.last_entry_price -
                                                position.entry_prices.back()) > 1e-8) {
                                position.last_entry_price = position.entry_prices.back();
                                cycle_state_changed = true;
                            }
                        }
                    }
                    if (bot.take_profit_scope == "TRADE" &&
                        bot.exchange != "PIONEX" &&
                        std::any_of(position.entry_sequences.begin(), position.entry_sequences.end(),
                                    [&position](int sequence) {
                                        return sequence > 0 &&
                                                position.checked_tp_sequences.find(sequence) ==
                                                        position.checked_tp_sequences.end();
                                    })) {
                        std::vector<int> filledSequences;
                        if (active_exchange.getFilledTradeTakeProfitSequences(
                                    bot.symbol, open_position, position.entry_sequences,
                                    position.checked_tp_sequences, filledSequences)) {
                            bool tpFillRecorded = false;
                            for (const int sequence : filledSequences) {
                                if (std::find(position.tp_filled_entry_sequences.begin(),
                                              position.tp_filled_entry_sequences.end(), sequence) ==
                                    position.tp_filled_entry_sequences.end()) {
                                    position.tp_filled_entry_sequences.push_back(sequence);
                                    cycle_state_changed = true;
                                    tpFillRecorded = true;
                                    std::cout << " [TP FILLED] Confirmed exchange fill for "
                                              << bot.symbol << " " << open_position.side
                                              << " entry sequence " << sequence << "." << std::endl;
                                }
                            }
                            if (tpFillRecorded) {
                                position.last_entry_price = latestUnfilledEntryPrice(
                                        position.entry_prices, position.entry_sequences,
                                        position.tp_filled_entry_sequences);
                            }
                        } else {
                            trade_tp_sync_available = false;
                        }
                    }
                    if (open_position.side == "LONG") has_long_position = true;
                    if (open_position.side == "SHORT") has_short_position = true;
                }
                for (const auto& [side, exists] :
                     std::vector<std::pair<std::string, bool>>{{"LONG", has_long_position},
                                                               {"SHORT", has_short_position}}) {
                    const std::string position_key = strategy_key + ":" + side;
                    if (!exists) {
                        auto position = positions.find(position_key);
                        if (position != positions.end() &&
                            (position->second.last_entry_price > 0.0 ||
                             position->second.entry_count > 0 ||
                             position->second.quantity > 0.0)) {
                            position->second = PositionState{};
                            cycle_state_changed = true;
                            std::cout << " [POSITION MONITOR] No " << side << " position remains for "
                                      << bot.symbol << "; resetting that trade cycle." << std::endl;
                        }
                    }
                }
                const auto longState = positions.find(long_key);
                const auto shortState = positions.find(short_key);
                if (longState != positions.end() &&
                    (longState->second.tp_filled_entry_sequences != bot.long_tp_filled_entry_sequences ||
                     std::abs(longState->second.last_entry_price - bot.last_long_entry_price) > 1e-8)) {
                    cycle_state_changed = true;
                }
                if (shortState != positions.end() &&
                    (shortState->second.tp_filled_entry_sequences != bot.short_tp_filled_entry_sequences ||
                     std::abs(shortState->second.last_entry_price - bot.last_short_entry_price) > 1e-8)) {
                    cycle_state_changed = true;
                }
                if (cycle_state_changed &&
                    !persistCycleState(config_fetcher, session.email, bot.symbol, positions)) {
                    std::cerr << " [WORKER STATE] Could not sync recovered/reset cycle progress for "
                              << bot.symbol << "." << std::endl;
                }

                std::vector<ActivePositionEntry> active_position_entries;
                if (bot.take_profit_scope == "TRADE" && trade_tp_sync_available) {
                    bool all_grid_entry_fills_verified = true;
                    for (const auto& open_position : open_positions) {
                        const std::string position_key = strategy_key + ":" + open_position.side;
                        const auto position = positions.find(position_key);
                        if (position == positions.end() || position->second.entry_sequences.empty() ||
                            position->second.entry_sequences.size() != position->second.entry_prices.size()) {
                            all_grid_entry_fills_verified = false;
                            std::cerr << " [GRID ENTRY SYNC] Tracked entry sequences are unavailable for "
                                      << bot.symbol << " " << open_position.side
                                      << "; chart will use the aggregate position average."
                                      << std::endl;
                            continue;
                        }

                        std::vector<PositionEntryFill> entry_fills;
                        if (!active_exchange.getPositionEntryFills(
                                    bot.symbol, open_position, position->second.entry_sequences,
                                    entry_fills)) {
                            all_grid_entry_fills_verified = false;
                            continue;
                        }
                        std::vector<ActivePositionEntry> side_entries;
                        if (!position_entry_fills::mapActiveEntries(
                                    open_position.side,
                                    position->second.entry_sequences,
                                    position->second.tp_filled_entry_sequences,
                                    entry_fills, side_entries)) {
                            std::cerr << " [GRID ENTRY SYNC] Could not match exchange fills to tracked "
                                      << open_position.side << " entries for " << bot.symbol
                                      << " (tracked sequences: "
                                      << position->second.entry_sequences.size()
                                      << ", exchange entry orders: " << entry_fills.size()
                                      << "); chart will use the aggregate position average."
                                      << std::endl;
                            all_grid_entry_fills_verified = false;
                            continue;
                        }
                        active_position_entries.insert(active_position_entries.end(),
                                                       side_entries.begin(), side_entries.end());
                    }
                    if (!all_grid_entry_fills_verified) active_position_entries.clear();
                }

                const int long_position_count = static_cast<int>(std::count_if(
                        open_positions.begin(), open_positions.end(),
                        [](const BitunixPosition& position) { return position.side == "LONG"; }));
                const int short_position_count = static_cast<int>(std::count_if(
                        open_positions.begin(), open_positions.end(),
                        [](const BitunixPosition& position) { return position.side == "SHORT"; }));

                if (!bot.active) {
                    int pending_order_count = 0;
                    std::vector<ActiveTakeProfitOrder> active_take_profit_orders;
                    const bool orders_available = active_exchange.getPendingBotTakeProfitOrders(
                            bot.symbol, active_take_profit_orders, pending_order_count);
                    persistSyncHealth(config_fetcher, session.email, bot.symbol, true,
                                      long_position_count, short_position_count,
                                      orders_available, pending_order_count,
                                      active_take_profit_orders, active_position_entries);
                    continue;
                }

                if (!std::isfinite(bot.take_profit_pct) ||
                    bot.take_profit_pct <= 0.0 || bot.take_profit_pct >= 1.0 ||
                    (bot.take_profit_scope != "CYCLE" && bot.take_profit_scope != "TRADE")) {
                    int pending_order_count = 0;
                    std::vector<ActiveTakeProfitOrder> active_take_profit_orders;
                    const bool orders_available = active_exchange.getPendingBotTakeProfitOrders(
                            bot.symbol, active_take_profit_orders, pending_order_count);
                    persistSyncHealth(config_fetcher, session.email, bot.symbol, true,
                                      long_position_count, short_position_count,
                                      orders_available, pending_order_count,
                                      active_take_profit_orders, active_position_entries);
                    std::cerr << " [ERROR] Invalid take-profit setting for " << bot.symbol
                              << "; expected 0 < percentage < 100 and scope CYCLE or TRADE."
                              << std::endl;
                    continue;
                }
                int pending_order_count = 0;
                std::vector<ActiveTakeProfitOrder> active_take_profit_orders;
                bool cycle_tp_sync_available = true;
                bool defer_entries_for_tp_sync = false;
                if (bot.take_profit_scope == "CYCLE") {
                    cycle_tp_sync_available = active_exchange.reconcileCycleTakeProfits(
                            bot.symbol, open_positions, bot.take_profit_pct, true,
                            &pending_order_count);
                    if (!cycle_tp_sync_available) {
                        std::cerr << " [DCA TP SYNC] Could not reconcile full-cycle take-profits for "
                                  << bot.symbol << "; refreshing indicators but deferring new entries."
                                  << std::endl;
                    }
                }
                const bool order_snapshot_available = active_exchange.getPendingBotTakeProfitOrders(
                        bot.symbol, active_take_profit_orders, pending_order_count);
                const bool order_sync_available = order_snapshot_available;
                defer_entries_for_tp_sync =
                        bot.take_profit_scope == "CYCLE" &&
                        (!cycle_tp_sync_available || !order_snapshot_available);
                if (!order_sync_available && bot.take_profit_scope == "TRADE") {
                    std::cerr << " [GRID PER-ENTRY ORDER SYNC] Could not read pending orders for "
                              << bot.symbol << "; per-entry TP management remains separate from "
                              << "cycle TP reconciliation." << std::endl;
                }
                if (!trade_tp_sync_available) {
                    std::cerr << " [GRID PER-ENTRY TP TRACKING] Could not verify one or more historical TP fills for "
                              << bot.symbol << "; pending-order sync status is reported separately."
                              << std::endl;
                }
                persistSyncHealth(config_fetcher, session.email, bot.symbol, true,
                                  long_position_count, short_position_count, order_sync_available,
                                  pending_order_count, active_take_profit_orders,
                                  active_position_entries);
                if (bot.exchange == "PIONEX" &&
                    (!trade_tp_sync_available || !order_sync_available)) {
                    std::cerr << " [PIONEX ORDER SYNC] Spot positions or take-profit orders could not "
                              << "be verified for " << bot.symbol << "; deferring new entries."
                              << std::endl;
                    continue;
                }

                bool is_oversold = !bot.rsi_indicators.empty();
                bool is_overbought = !bot.rsi_indicators.empty();
                bool all_rsi_valid = !bot.rsi_indicators.empty();
                double signal_rsi = -1.0;
                double last_close = 0.0;
                std::vector<IndicatorStatus> indicator_statuses;
                for (const auto& indicator : bot.rsi_indicators) {
                    std::vector<double> closes;
                    const int kline_limit = std::max(50, indicator.period * 3);
                    if (!market_analyzer.fetchClosingPrices(bot.symbol, indicator.timeframe, kline_limit, closes)) {
                        std::cerr << "       -> [ERROR] Failed to fetch RSI klines for "
                                  << indicator.timeframe << std::endl;
                        all_rsi_valid = false;
                        is_oversold = false;
                        is_overbought = false;
                        indicator_statuses.push_back({"RSI", "RSI " + std::to_string(indicator.period),
                                                      indicator.timeframe, false, false, false});
                        continue;
                    }
                    const double rsi = market_analyzer.calculateWildersRSI(closes, indicator.period);
                    if (rsi < 0.0) {
                        all_rsi_valid = false;
                        is_oversold = false;
                        is_overbought = false;
                        indicator_statuses.push_back({"RSI", "RSI " + std::to_string(indicator.period),
                                                      indicator.timeframe, false, false, false});
                        continue;
                    }
                    const bool long_passed = rsi <= indicator.oversold;
                    const bool short_passed = rsi >= indicator.overbought;
                    indicator_statuses.push_back({"RSI", "RSI " + std::to_string(indicator.period),
                                                  indicator.timeframe, true, long_passed, short_passed});
                    std::cout << "       -> RSI (" << indicator.timeframe << ", "
                              << indicator.period << "): " << rsi
                              << " | oversold <= " << indicator.oversold
                              << ", overbought >= " << indicator.overbought << std::endl;
                    if (signal_rsi < 0.0) signal_rsi = rsi;
                    is_oversold = is_oversold && long_passed;
                    is_overbought = is_overbought && short_passed;
                    if (last_close <= 0.0 && !closes.empty()) last_close = closes.back();
                }

                bool all_volume_surges = true;
                for (const auto& indicator : bot.volume_indicators) {
                    const auto surge = market_analyzer.fetchVolumeSurge(
                            bot.symbol, indicator.timeframe, indicator.multiplier);
                    const bool passed = surge.value_or(false);
                    all_volume_surges = all_volume_surges && passed && surge.has_value();
                    std::cout << "       -> Volume (" << indicator.timeframe << ", ×"
                              << indicator.multiplier << "): "
                              << (surge.has_value() ? (passed ? "passed" : "failed")
                                                    : "unavailable")
                              << std::endl;
                    indicator_statuses.push_back({
                            "VOLUME", "Volume ×" + std::to_string(indicator.multiplier),
                            indicator.timeframe, surge.has_value(), passed, passed});
                }

                bool all_bullish_hammers = bot.hammer_indicators.empty();
                bool all_bearish_hammers = bot.hammer_indicators.empty();
                std::vector<HammerCandleGate> hammer_candle_gates;
                for (std::size_t index = 0; index < bot.hammer_indicators.size(); ++index) {
                    const auto& hammer = bot.hammer_indicators[index];
                    bool bullish_hammer = false;
                    bool bearish_hammer = false;
                    bool evaluated = false;
                    const std::string kline_url =
                            "https://api.binance.com/api/v3/klines?symbol=" + bot.symbol +
                            "&interval=" + hammer.timeframe + "&limit=2";
                    const std::string kline_resp = fetchUrl(kline_url);

                    if (!kline_resp.empty()) {
                        try {
                            const auto klines = nlohmann::json::parse(kline_resp);
                            if (klines.is_array() && klines.size() >= 2 &&
                                klines[klines.size() - 2].is_array() &&
                                klines[klines.size() - 2].size() > 4) {
                                const auto& closed_candle = klines[klines.size() - 2];
                                const long long open_time_ms = closed_candle[0].get<long long>();
                                const double open = std::stod(closed_candle[1].get<std::string>());
                                const double high = std::stod(closed_candle[2].get<std::string>());
                                const double low = std::stod(closed_candle[3].get<std::string>());
                                const double close = std::stod(closed_candle[4].get<std::string>());

                                bullish_hammer = market_analyzer.hammerPattern(
                                        open, high, low, close, true, hammer.multiplier);
                                bearish_hammer = market_analyzer.hammerPattern(
                                        open, high, low, close, false, hammer.multiplier);
                                evaluated = true;

                                int threshold_seconds = 90;
                                if (hammer.timeframe == "1m") threshold_seconds = 30;
                                else if (hammer.timeframe == "3m") threshold_seconds = 90;
                                else if (hammer.timeframe == "5m") threshold_seconds = 150;
                                else if (hammer.timeframe == "15m") threshold_seconds = 450;
                                const std::string indicator_key =
                                        strategy_key + ":hammer:" + hammer.timeframe + ":" +
                                        std::to_string(index);
                                hammer_candle_gates.push_back({
                                        indicator_key, open_time_ms, threshold_seconds});
                            }
                        } catch (const std::exception& e) {
                            std::cerr << "       -> [ERROR] Failed to parse closed candle: "
                                      << e.what() << std::endl;
                        }
                    }
                    all_bullish_hammers = all_bullish_hammers && bullish_hammer;
                    all_bearish_hammers = all_bearish_hammers && bearish_hammer;
                    std::cout << "       -> Hammer (" << hammer.timeframe << ", ×"
                              << hammer.multiplier << "): "
                              << (evaluated ? "evaluated" : "unavailable")
                              << ", bullish=" << (bullish_hammer ? "yes" : "no")
                              << ", bearish=" << (bearish_hammer ? "yes" : "no")
                              << std::endl;
                    indicator_statuses.push_back({
                            "HAMMER", "Hammer ×" + std::to_string(hammer.multiplier),
                            hammer.timeframe, evaluated, bullish_hammer, bearish_hammer});
                }

                if (!config_fetcher.persistIndicatorState(session.email, bot.symbol, indicator_statuses)) {
                    std::cerr << " [WORKER STATE] Could not sync indicator status for "
                              << bot.symbol << "." << std::endl;
                }

                if (bot.trading_side != "BOTH" && bot.trading_side != "LONG" &&
                    bot.trading_side != "SHORT") {
                    std::cerr << " [ERROR] Invalid trading_side for " << bot.symbol
                              << "; indicators refreshed, but signals are disabled until corrected."
                              << std::endl;
                    continue;
                }

                const bool long_conditions_passed = signal_rsi >= 0.0 && all_rsi_valid &&
                        (bot.trading_side == "LONG" || bot.trading_side == "BOTH") &&
                        is_oversold && all_volume_surges && all_bullish_hammers;
                const bool short_conditions_passed = signal_rsi >= 0.0 && all_rsi_valid &&
                        (bot.trading_side == "SHORT" || bot.trading_side == "BOTH") &&
                        is_overbought && all_volume_surges && all_bearish_hammers;
                bool any_hammer_candle_ready = bot.hammer_indicators.empty();
                for (const auto& gate : hammer_candle_gates) {
                    any_hammer_candle_ready = market_analyzer.isCandleReady(
                            gate.indicator_key, gate.candle_open_time_ms, gate.threshold_seconds) ||
                            any_hammer_candle_ready;
                }
                const bool long_signal = long_conditions_passed && any_hammer_candle_ready;
                const bool short_signal = short_conditions_passed && any_hammer_candle_ready;
                const auto markHammerCandleAttempt = [&]() {
                    for (const auto& gate : hammer_candle_gates) {
                        market_analyzer.markCandleSignalAttempted(
                                gate.indicator_key, gate.candle_open_time_ms);
                    }
                };
                const char* volume_status = bot.volume_indicators.empty()
                        ? "disabled" : all_volume_surges ? "yes" : "no";
                const char* bullish_hammer_status = bot.hammer_indicators.empty()
                        ? "disabled" : all_bullish_hammers ? "yes" : "no";
                const char* bearish_hammer_status = bot.hammer_indicators.empty()
                        ? "disabled" : all_bearish_hammers ? "yes" : "no";
                const char* hammer_candle_status = bot.hammer_indicators.empty()
                        ? "disabled" : hammer_candle_gates.empty()
                                ? "unavailable" : any_hammer_candle_ready
                                        ? "ready" : "already attempted or waiting";
                std::cout << "       -> Conditions: long_rsi=" << (is_oversold ? "yes" : "no")
                          << ", short_rsi=" << (is_overbought ? "yes" : "no")
                          << ", volume=" << volume_status
                          << ", bullish_hammer=" << bullish_hammer_status
                          << ", bearish_hammer=" << bearish_hammer_status
                          << ", hammer_candle=" << hammer_candle_status
                          << std::endl;
                if (defer_entries_for_tp_sync) {
                    std::cout << "       -> New entry deferred because cycle take-profit orders are not synced."
                              << std::endl;
                    continue;
                }
                if (long_signal) {
                    std::cout << " [SIGNAL - BUY] " << bot.symbol << " All configured indicators are bullish." << std::endl;
                    executeOrderAndNotify(active_exchange, session.email, bot, "BUY",
                                          "All configured indicators bullish", signal_rsi,
                                          last_close, positions, config_fetcher,
                                          markHammerCandleAttempt);
                } else if (short_signal) {
                    std::cout << " [SIGNAL - SELL] " << bot.symbol << " All configured indicators are bearish." << std::endl;
                    executeOrderAndNotify(active_exchange, session.email, bot, "SELL",
                                          "All configured indicators bearish", signal_rsi,
                                          last_close, positions, config_fetcher,
                                          markHammerCandleAttempt);
                } else if (long_conditions_passed || short_conditions_passed) {
                    std::cout << "       -> Indicator conditions pass; waiting for a fresh eligible hammer candle."
                              << std::endl;
                } else if (!all_rsi_valid) {
                    std::cerr << "       -> [WARNING] No valid values for every configured RSI indicator." << std::endl;
                } else {
                    std::cout << "       -> Not all configured indicators agree. Holding position." << std::endl;
                }
            }
            }
            for (auto position = positions.begin(); position != positions.end();) {
                const bool strategyStillActive = std::any_of(
                        active_strategy_keys.begin(), active_strategy_keys.end(),
                        [&position](const std::string& key) {
                            return position->first.rfind(key + ":", 0) == 0;
                        });
                if (!strategyStillActive) {
                    restored_position_keys.erase(position->first);
                    position = positions.erase(position);
                }
                else ++position;
            }
        } else {
            std::cerr << "[WARNING] Failed to sync active configs from API. Retrying next cycle..." << std::endl;
        }

        std::this_thread::sleep_for(std::chrono::seconds(10));
    }

    return 0;
}