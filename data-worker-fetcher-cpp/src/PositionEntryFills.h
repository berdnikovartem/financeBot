#pragma once

#include "ActivePositionEntry.h"

#include <algorithm>
#include <cstddef>
#include <cmath>
#include <cctype>
#include <exception>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

struct PositionEntryFill {
    std::string order_id;
    double price = 0.0;
    int entry_sequence = 0;
};

namespace position_entry_fills {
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

inline bool numberField(const json& object, const char* key, double& value) {
    if (!object.contains(key) || object[key].is_null()) return false;
    try {
        if (object[key].is_string()) {
            const std::string text = object[key].get<std::string>();
            std::size_t parsedLength = 0;
            value = std::stod(text, &parsedLength);
            if (parsedLength != text.size()) return false;
        } else {
            value = object[key].get<double>();
        }
    } catch (const std::exception&) {
        return false;
    }
    return std::isfinite(value);
}

inline bool timestampField(const json& object, long long& value) {
    if (!object.contains("ctime") || object["ctime"].is_null()) return false;
    try {
        if (object["ctime"].is_string()) {
            const std::string text = object["ctime"].get<std::string>();
            std::size_t parsedLength = 0;
            value = std::stoll(text, &parsedLength);
            if (parsedLength != text.size()) return false;
        } else if (object["ctime"].is_number_integer()) {
            value = object["ctime"].get<long long>();
        } else if (object["ctime"].is_number_unsigned()) {
            const auto unsignedValue = object["ctime"].get<unsigned long long>();
            if (unsignedValue > static_cast<unsigned long long>(
                    std::numeric_limits<long long>::max())) {
                return false;
            }
            value = static_cast<long long>(unsignedValue);
        } else {
            return false;
        }
    } catch (const std::exception&) {
        return false;
    }
    return value >= 0;
}

inline bool parse(const json& tradeList, const std::string& entrySide,
                  std::vector<PositionEntryFill>& fills) {
    if (!tradeList.is_array() || (entrySide != "BUY" && entrySide != "SELL")) return false;

    struct OrderFill {
        std::string order_id;
        double notional = 0.0;
        double quantity = 0.0;
        long long timestamp = 0;
        std::size_t first_seen_index = 0;
    };

    std::vector<OrderFill> orders;
    std::unordered_map<std::string, std::size_t> orderIndexes;
    std::size_t tradeIndex = 0;
    for (const auto& trade : tradeList) {
        if (!trade.is_object()) return false;
        std::string side = stringField(trade, "side");
        std::transform(side.begin(), side.end(), side.begin(),
                       [](unsigned char character) { return static_cast<char>(std::toupper(character)); });
        if (side != entrySide) {
            ++tradeIndex;
            continue;
        }

        const std::string orderId = stringField(trade, "orderId");
        double price = 0.0;
        double quantity = 0.0;
        long long timestamp = 0;
        if (orderId.empty() || !numberField(trade, "price", price) ||
            !numberField(trade, "qty", quantity) || price <= 0.0 || quantity <= 0.0 ||
            !timestampField(trade, timestamp)) {
            return false;
        }

        const auto [iterator, inserted] = orderIndexes.emplace(orderId, orders.size());
        if (inserted) {
            orders.push_back({orderId, 0.0, 0.0, timestamp, tradeIndex});
        }
        OrderFill& order = orders[iterator->second];
        const double notional = price * quantity;
        if (!std::isfinite(notional) || !std::isfinite(order.notional + notional) ||
            !std::isfinite(order.quantity + quantity)) {
            return false;
        }
        order.notional += notional;
        order.quantity += quantity;
        order.timestamp = std::min(order.timestamp, timestamp);
        ++tradeIndex;
    }

    std::sort(orders.begin(), orders.end(), [](const OrderFill& left, const OrderFill& right) {
        if (left.timestamp != right.timestamp) return left.timestamp < right.timestamp;
        return left.first_seen_index > right.first_seen_index;
    });

    std::vector<PositionEntryFill> parsed;
    parsed.reserve(orders.size());
    for (const auto& order : orders) {
        const double price = order.notional / order.quantity;
        if (!std::isfinite(price) || price <= 0.0) return false;
        parsed.push_back({order.order_id, price});
    }
    fills = std::move(parsed);
    return true;
}

inline bool mapActiveEntries(const std::string& direction,
                             const std::vector<int>& entrySequences,
                             const std::vector<int>& filledSequences,
                             const std::vector<PositionEntryFill>& fills,
                             std::vector<ActivePositionEntry>& entries) {
    if ((direction != "LONG" && direction != "SHORT") ||
        entrySequences.size() != fills.size()) {
        return false;
    }

    std::unordered_set<int> uniqueSequences;
    const std::unordered_set<int> filled(filledSequences.begin(), filledSequences.end());
    std::vector<ActivePositionEntry> mapped;
    mapped.reserve(fills.size());
    for (std::size_t index = 0; index < fills.size(); ++index) {
        const int sequence = entrySequences[index];
        const double price = fills[index].price;
        if (sequence <= 0 || !uniqueSequences.insert(sequence).second ||
            !std::isfinite(price) || price <= 0.0) {
            return false;
        }
        if (filled.find(sequence) == filled.end()) {
            mapped.push_back({direction, sequence, price});
        }
    }
    entries = std::move(mapped);
    return true;
}
}
