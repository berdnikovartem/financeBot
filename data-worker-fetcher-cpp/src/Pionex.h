#pragma once

#include "TradingExchange.h"
#include <map>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

class PionexExchange : public TradingExchange {
private:
    std::string apiKey;
    std::string apiSecret;
    std::string orderIdPrefix;

    bool request(const std::string& method, const std::string& path,
                 std::map<std::string, std::string> query,
                 const nlohmann::json& body, nlohmann::json& response) const;
    bool getOrders(const std::string& symbol, const std::string& endpoint,
                   std::vector<nlohmann::json>& orders) const;
    bool getOrderByClientId(const std::string& symbol, const std::string& clientOrderId,
                            nlohmann::json& order, bool& found) const;
    bool getOrderById(const std::string& symbol, const std::string& orderId,
                      nlohmann::json& order) const;
    bool cancelOrder(const std::string& symbol, const nlohmann::json& order) const;
    bool isBotOrder(const nlohmann::json& order) const;
    bool isTakeProfitOrder(const nlohmann::json& order) const;
    bool placeLimitSell(const std::string& symbol, double quantity, double price,
                        const std::string& clientOrderId) const;

public:
    PionexExchange(const std::string& key, const std::string& secret,
                   const std::string& strategyIdentity,
                   const std::string& strategySymbol);

    static std::string toPionexSymbol(const std::string& symbol);
    static bool isSupportedSymbol(const std::string& symbol);

    bool placeOrder(const std::string& symbol, const std::string& side,
                    const std::string& positionSide, const std::string& tradeSide,
                    double quantity, int entrySequence, double referencePrice,
                    int* exchangeEntrySequence, double* executedQuantity,
                    double* executedPrice) override;
    bool placeTradeTakeProfitLimit(const std::string& symbol, const BitunixPosition& position,
                                   double quantity, double targetPrice, int entrySequence) override;
    bool getFilledTradeTakeProfitSequences(const std::string& symbol,
                                           const BitunixPosition& position,
                                           const std::vector<int>& entrySequences,
                                           std::unordered_set<int>& checkedSequences,
                                           std::vector<int>& filledSequences) override;
    bool getPendingBotTakeProfitOrders(const std::string& symbol,
                                       std::vector<ActiveTakeProfitOrder>& orders,
                                       int& pendingOrderCount) override;
    bool getPendingOrderCount(const std::string& symbol, int& count) override;
    bool getPendingPositions(const std::string& symbol,
                             std::vector<BitunixPosition>& positions) override;
    bool getPositionEntryFills(const std::string& symbol, const BitunixPosition& position,
                               const std::vector<int>& entrySequences,
                               std::vector<PositionEntryFill>& fills) override;
    bool reconcileCycleTakeProfits(const std::string& symbol,
                                   const std::vector<BitunixPosition>& positions,
                                   double takeProfitPercentage,
                                   bool updateOpenPositionOrders = true,
                                   int* pendingOrderCount = nullptr) override;
    bool openLong(const std::string& symbol, double quantity) override;
    bool closeLong(const std::string& symbol, double quantity) override;
    bool openShort(const std::string& symbol, double quantity) override;
    bool closeShort(const std::string& symbol, double quantity) override;
};
