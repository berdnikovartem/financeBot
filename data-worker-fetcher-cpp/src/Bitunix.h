#pragma once
#include "TradingExchange.h"
#include <string>

class BitunixExchange : public TradingExchange {
private:
    std::string apiKey;
    std::string apiSecret;
    std::string baseUrl;

    // Helper for libcurl
    static size_t WriteCallback(void* contents, size_t size, size_t nmemb, void* userp);

public:
    BitunixExchange(const std::string& key, const std::string& secret);

    BitunixExchange();

    // Core private method to handle the actual HTTP POST request
    bool placeOrder(const std::string& symbol, const std::string& side, const std::string& positionSide,
                    const std::string& tradeSide, double quantity, int entrySequence,
                    double referencePrice, int* exchangeEntrySequence,
                    double* executedQuantity, double* executedPrice) override;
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
    bool getPendingPositions(const std::string& symbol, std::vector<BitunixPosition>& positions) override;
    bool getPositionEntryFills(const std::string& symbol, const BitunixPosition& position,
                               const std::vector<int>& entrySequences,
                               std::vector<PositionEntryFill>& fills) override;
    bool reconcileCycleTakeProfits(const std::string& symbol,
                                   const std::vector<BitunixPosition>& positions,
                                   double takeProfitPercentage,
                                   bool updateOpenPositionOrders = true,
                                   int* pendingOrderCount = nullptr) override;


    // Position Management Methods
    bool openLong(const std::string& symbol, double quantity) override;
    bool closeLong(const std::string& symbol, double quantity) override;
    
    bool openShort(const std::string& symbol, double quantity) override;
    bool closeShort(const std::string& symbol, double quantity) override;
};