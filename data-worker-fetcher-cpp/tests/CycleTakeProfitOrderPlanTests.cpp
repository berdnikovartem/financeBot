#include "CycleTakeProfitOrderPlan.h"

#include <iostream>

int main() {
    using nlohmann::json;

    const std::string prefix = "fbcy-position-";
    const json pendingOrders = json::array({
        {{"orderId", "stale"}, {"clientId", prefix + "stale"}, {"symbol", "XRPUSDT"},
         {"orderType", "LIMIT"}, {"tradeSide", "CLOSE"}, {"side", "SELL"},
         {"qty", "2"}, {"price", "0.92"}},
        {{"orderId", "manual"}, {"clientId", "manual"}, {"symbol", "XRPUSDT"},
         {"orderType", "LIMIT"}, {"tradeSide", "CLOSE"}, {"side", "SELL"},
         {"qty", "4"}, {"price", "0.93"}},
        {{"orderId", "other-position"}, {"clientId", "fbcy-other-position-1"},
         {"symbol", "XRPUSDT"}, {"orderType", "LIMIT"}, {"tradeSide", "CLOSE"},
         {"side", "SELL"}, {"qty", "4"}, {"price", "0.93"}}
    });

    const auto stalePlan = cycle_take_profit::planOrders(
            pendingOrders, prefix, "XRPUSDT", "SELL", 4.0, 0.93);
    if (stalePlan.kept_order_index != -1 ||
        stalePlan.managed_order_indexes != std::vector<std::size_t>{0}) {
        std::cerr << "A stale managed TP must be identified for cancellation before replacement."
                  << std::endl;
        return 1;
    }

    const json matchingOrders = json::array({
        {{"orderId", "matching"}, {"clientId", prefix + "matching"}, {"symbol", "XRPUSDT"},
         {"orderType", "LIMIT"}, {"side", "SELL"},
         {"qty", "4"}, {"price", "0.93"}},
        {{"orderId", "duplicate"}, {"clientId", prefix + "duplicate"}, {"symbol", "XRPUSDT"},
         {"orderType", "LIMIT"}, {"tradeSide", "CLOSE"}, {"side", "SELL"},
         {"qty", "4"}, {"price", "0.93"}}
    });
    const auto matchingPlan = cycle_take_profit::planOrders(
            matchingOrders, prefix, "XRPUSDT", "SELL", 4.0, 0.93);
    if (matchingPlan.kept_order_index != 0 ||
        matchingPlan.managed_order_indexes != std::vector<std::size_t>{0, 1}) {
        std::cerr << "A matching TP should be kept while duplicate managed TPs are identified."
                  << std::endl;
        return 1;
    }

    std::cout << "Cycle TP order planning tests passed." << std::endl;
    return 0;
}
