#include "TradeEntryState.h"

#include <cmath>
#include <iostream>
#include <string>

int main() {
    bool passed = true;
    const auto verify = [&passed](bool condition, const std::string& description) {
        if (!condition) {
            std::cerr << "FAIL: " << description << std::endl;
            passed = false;
        }
    };

    verify(std::abs(latestUnfilledEntryPrice({12.0, 10.0}, {1, 2}, {2}) - 12.0) < 1e-10,
           "last entry falls back to the newest entry with an unfilled TP");
    verify(std::abs(latestUnfilledEntryPrice({12.0, 10.0}, {1, 2}, {1}) - 10.0) < 1e-10,
           "a filled older entry does not replace a newer open entry");
    verify(latestUnfilledEntryPrice({12.0, 10.0}, {1, 2}, {1, 2}) == 0.0,
           "no last entry is reported when every tracked TP is filled");
    verify(std::abs(latestUnfilledEntryPrice({12.0, 10.0}, {0, 2}, {2}) - 12.0) < 1e-10,
           "entries with unknown legacy sequence remain conservatively open");

    return passed ? 0 : 1;
}
