#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

inline double latestUnfilledEntryPrice(const std::vector<double>& entryPrices,
                                       const std::vector<int>& entrySequences,
                                       const std::vector<int>& tpFilledSequences) {
    for (std::size_t offset = entryPrices.size(); offset > 0; --offset) {
        const std::size_t index = offset - 1;
        const int sequence = index < entrySequences.size() ? entrySequences[index] : 0;
        if (sequence > 0 &&
            std::find(tpFilledSequences.begin(), tpFilledSequences.end(), sequence) !=
                    tpFilledSequences.end()) {
            continue;
        }
        return entryPrices[index];
    }
    return 0.0;
}
