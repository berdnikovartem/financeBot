#pragma once

#include <string>

struct ActiveTakeProfitOrder {
    std::string order_id;
    std::string direction;
    double price = 0.0;
};
