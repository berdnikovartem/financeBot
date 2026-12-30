#pragma once

#include "ActiveTakeProfitOrder.h"
#include "PositionEntryFills.h"
#include <string>
#include <unordered_set>
#include <vector>

struct BitunixPosition {
    std::string position_id;
    std::string symbol;
    std::string side;
    double quantity = 0.0;
    double average_open_price = 0.0;
};

class TradingExchange {
public:
    virtual ~TradingExchange() = default;

    virtual bool placeOrder(const std::string& symbol, const std::string& side,
                            const std::string& positionSide, const std::string& tradeSide,
                            double quantity, int entrySequence, double referencePrice,
                            int* exchangeEntrySequence, double* executedQuantity,
                            double* executedPrice) = 0;
    virtual bool placeTradeTakeProfitLimit(const std::string& symbol, const BitunixPosition& position,
                                           double quantity, double targetPrice, int entrySequence) = 0;
    virtual bool getFilledTradeTakeProfitSequences(const std::string& symbol,
                                                   const BitunixPosition& position,
                                                   const std::vector<int>& entrySequences,
                                                   std::unordered_set<int>& checkedSequences,
                                                   std::vector<int>& filledSequences) = 0;
    virtual bool getPendingBotTakeProfitOrders(const std::string& symbol,
                                               std::vector<ActiveTakeProfitOrder>& orders,
                                               int& pendingOrderCount) = 0;
    virtual bool getPendingOrderCount(const std::string& symbol, int& count) = 0;
    virtual bool getPendingPositions(const std::string& symbol,
                                     std::vector<BitunixPosition>& positions) = 0;
    virtual bool getPositionEntryFills(const std::string& symbol, const BitunixPosition& position,
                                       const std::vector<int>& entrySequences,
                                       std::vector<PositionEntryFill>& fills) = 0;
    virtual bool reconcileCycleTakeProfits(const std::string& symbol,
                                           const std::vector<BitunixPosition>& positions,
                                           double takeProfitPercentage,
                                           bool updateOpenPositionOrders = true,
                                           int* pendingOrderCount = nullptr) = 0;
    virtual bool openLong(const std::string& symbol, double quantity) = 0;
    virtual bool closeLong(const std::string& symbol, double quantity) = 0;
    virtual bool openShort(const std::string& symbol, double quantity) = 0;
    virtual bool closeShort(const std::string& symbol, double quantity) = 0;
};
