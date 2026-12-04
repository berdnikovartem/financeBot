#include "PendingTakeProfitOrders.h"

#include <iostream>

int main() {
    using nlohmann::json;

    std::vector<ActiveTakeProfitOrder> orders;
    int pendingOrderCount = 0;
    const json pendingOrders = json::array({
        {{"orderId", "long-tp"}, {"clientId", "fbtr-long"}, {"symbol", "XRPUSDT"},
         {"orderType", "LIMIT"}, {"tradeSide", "CLOSE"}, {"side", "SELL"}, {"price", "0.92"}},
        {{"orderId", "short-tp"}, {"clientId", "fbcy-short"}, {"symbol", "XRPUSDT"},
         {"orderType", "LIMIT"}, {"tradeSide", "CLOSE"}, {"side", "BUY"}, {"price", 0.81}},
        {{"orderId", "manual-order"}, {"clientId", "manual"}, {"symbol", "XRPUSDT"},
         {"orderType", "LIMIT"}, {"tradeSide", "CLOSE"}, {"side", "SELL"}, {"price", 0.95}}
    });

    if (!pending_take_profit::parse(pendingOrders, "XRPUSDT", orders, pendingOrderCount) ||
        pendingOrderCount != 3 || orders.size() != 2 ||
        orders[0].order_id != "long-tp" || orders[0].direction != "LONG" ||
        orders[0].price != 0.92 || orders[1].order_id != "short-tp" ||
        orders[1].direction != "SHORT" || orders[1].price != 0.81) {
        std::cerr << "Expected only actual managed pending TP orders to be exposed." << std::endl;
        return 1;
    }

    const auto previousOrders = orders;
    const int previousCount = pendingOrderCount;
    const json malformedManagedOrder = json::array({
        {{"orderId", "bad-tp"}, {"clientId", "fbtr-invalid"}, {"symbol", "XRPUSDT"},
         {"orderType", "LIMIT"}, {"tradeSide", "CLOSE"}, {"side", "SELL"}}
    });
    if (pending_take_profit::parse(
                malformedManagedOrder, "XRPUSDT", orders, pendingOrderCount) ||
        orders.size() != previousOrders.size() || pendingOrderCount != previousCount) {
        std::cerr << "Malformed managed TP orders must not replace the last valid snapshot." << std::endl;
        return 1;
    }

    std::cout << "Pending TP order parsing tests passed." << std::endl;
    return 0;
}
