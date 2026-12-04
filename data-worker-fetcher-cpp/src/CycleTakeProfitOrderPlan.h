#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <exception>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace cycle_take_profit {
using json = nlohmann::json;

struct OrderPlan {
    int kept_order_index = -1;
    std::vector<std::size_t> managed_order_indexes;
};

inline std::string stringField(const json& order, const char* key) {
    if (!order.contains(key) || order[key].is_null()) return {};
    if (order[key].is_string()) return order[key].get<std::string>();
    return {};
}

inline bool numberField(const json& order, const char* key, double& value) {
    if (!order.contains(key)) return false;
    try {
        value = order[key].is_string()
                ? std::stod(order[key].get<std::string>())
                : order[key].get<double>();
    } catch (const std::exception&) {
        return false;
    }
    return std::isfinite(value);
}

inline std::string uppercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char character) {
                       return static_cast<char>(std::toupper(character));
                   });
    return value;
}

inline OrderPlan planOrders(const json& pendingOrders, const std::string& clientPrefix,
                            const std::string& symbol, const std::string& closeSide,
                            double quantity, double targetPrice) {
    OrderPlan plan;
    if (!pendingOrders.is_array()) return plan;

    for (std::size_t index = 0; index < pendingOrders.size(); ++index) {
        const auto& order = pendingOrders[index];
        if (!order.is_object()) continue;
        const std::string clientId = stringField(order, "clientId");
        if (clientId.rfind(clientPrefix, 0) != 0) continue;

        plan.managed_order_indexes.push_back(index);
        std::string orderType = stringField(order, "orderType");
        if (orderType.empty()) orderType = stringField(order, "type");
        double orderQuantity = 0.0;
        double orderPrice = 0.0;
        const bool matches = stringField(order, "symbol") == symbol &&
                uppercase(stringField(order, "side")) == closeSide &&
                uppercase(orderType) == "LIMIT" &&
                numberField(order, "qty", orderQuantity) &&
                numberField(order, "price", orderPrice) &&
                std::abs(orderQuantity - quantity) < 1e-10 &&
                std::abs(orderPrice - targetPrice) < 1e-10;
        if (matches && plan.kept_order_index < 0) {
            plan.kept_order_index = static_cast<int>(index);
        }
    }
    return plan;
}
}
