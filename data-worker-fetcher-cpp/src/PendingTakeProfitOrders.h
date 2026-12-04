#pragma once

#include "ActiveTakeProfitOrder.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <exception>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace pending_take_profit {
using json = nlohmann::json;

inline std::string stringField(const json& object, const char* key) {
    if (!object.contains(key) || object[key].is_null()) return {};
    if (object[key].is_string()) return object[key].get<std::string>();
    if (object[key].is_number_unsigned()) {
        return std::to_string(object[key].get<unsigned long long>());
    }
    if (object[key].is_number_integer()) {
        return std::to_string(object[key].get<long long>());
    }
    return {};
}

inline bool parse(const json& pendingOrders, const std::string& symbol,
                  std::vector<ActiveTakeProfitOrder>& orders, int& pendingOrderCount) {
    if (!pendingOrders.is_array()) return false;

    std::vector<ActiveTakeProfitOrder> parsedOrders;
    for (const auto& order : pendingOrders) {
        if (!order.is_object()) return false;
        const std::string clientId = stringField(order, "clientId");
        if (clientId.rfind("fbtr", 0) != 0 && clientId.rfind("fbcy", 0) != 0) continue;

        std::string orderType = stringField(order, "orderType");
        if (orderType.empty()) orderType = stringField(order, "type");
        std::transform(orderType.begin(), orderType.end(), orderType.begin(),
                       [](unsigned char character) { return static_cast<char>(std::toupper(character)); });
        std::string tradeSide = stringField(order, "tradeSide");
        std::transform(tradeSide.begin(), tradeSide.end(), tradeSide.begin(),
                       [](unsigned char character) { return static_cast<char>(std::toupper(character)); });
        std::string side = stringField(order, "side");
        std::transform(side.begin(), side.end(), side.begin(),
                       [](unsigned char character) { return static_cast<char>(std::toupper(character)); });
        const std::string orderSymbol = stringField(order, "symbol");

        double price = 0.0;
        try {
            if (!order.contains("price")) return false;
            price = order["price"].is_string()
                    ? std::stod(order["price"].get<std::string>())
                    : order["price"].get<double>();
        } catch (const std::exception&) {
            return false;
        }

        const std::string direction = side == "SELL" ? "LONG" : side == "BUY" ? "SHORT" : "";
        const std::string orderId = stringField(order, "orderId");
        if ((!orderSymbol.empty() && orderSymbol != symbol) || orderType != "LIMIT" ||
            tradeSide != "CLOSE" || orderId.empty() || direction.empty() ||
            !std::isfinite(price) || price <= 0.0) {
            return false;
        }
        parsedOrders.push_back({orderId, direction, price});
    }

    orders = std::move(parsedOrders);
    pendingOrderCount = static_cast<int>(pendingOrders.size());
    return true;
}
}
