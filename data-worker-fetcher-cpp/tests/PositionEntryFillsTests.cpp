#include "PositionEntryFills.h"

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using nlohmann::json;

int main() {
    bool passed = true;
    const auto verify = [&passed](bool condition, const std::string& description) {
        if (!condition) {
            std::cerr << "FAIL: " << description << std::endl;
            passed = false;
        }
    };

    std::vector<PositionEntryFill> fills;
    const json trades = json::array({
        {{"orderId", "entry-2"}, {"side", "BUY"}, {"qty", "0.1"},
         {"price", "12.4"}, {"ctime", 200}},
        {{"orderId", "entry-2"}, {"side", "BUY"}, {"qty", "0.1"},
         {"price", "12.2"}, {"ctime", 201}},
        {{"orderId", "close-1"}, {"side", "SELL"}, {"qty", "0.1"},
         {"price", "13.0"}, {"ctime", 250}},
        {{"orderId", "entry-1"}, {"side", "BUY"}, {"qty", "0.2"},
         {"price", "10.0"}, {"ctime", 100}}
    });

    verify(position_entry_fills::parse(trades, "BUY", fills),
           "history trade fills parse successfully");
    verify(fills.size() == 2, "close fills are excluded and split executions are grouped by order");
    if (fills.size() == 2) {
        verify(fills[0].order_id == "entry-1" && std::abs(fills[0].price - 10.0) < 1e-10,
               "entry fills are ordered chronologically");
        verify(fills[1].order_id == "entry-2" && std::abs(fills[1].price - 12.3) < 1e-10,
               "split executions use their quantity-weighted fill price");
    }

    std::vector<ActivePositionEntry> activeEntries;
    verify(position_entry_fills::mapActiveEntries(
                   "LONG", {1, 2}, {2}, fills, activeEntries),
           "verified exchange fills map to tracked entry sequences");
    verify(activeEntries.size() == 1 && activeEntries.front().entry_sequence == 1 &&
                   activeEntries.front().price == 10.0,
           "take-profit-filled entries are excluded from active grid levels");
    verify(!position_entry_fills::mapActiveEntries(
                   "LONG", {1}, {}, fills, activeEntries),
           "unmatched fills are rejected instead of paired with the wrong grid");

    const json malformed = json::array({
        {{"orderId", "bad-entry"}, {"side", "BUY"}, {"qty", "0.1"},
         {"price", "12.4"}}
    });
    verify(!position_entry_fills::parse(malformed, "BUY", fills),
           "incomplete entry fills are rejected instead of inferred");

    return passed ? 0 : 1;
}
