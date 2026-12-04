#pragma once

#include <string>

struct ActivePositionEntry {
    std::string direction;
    int entry_sequence = 0;
    double price = 0.0;
};
