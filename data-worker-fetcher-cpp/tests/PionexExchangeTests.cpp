#include "Pionex.h"

#include <cassert>

int main() {
    assert(PionexExchange::toPionexSymbol("BTCUSDT") == "BTC_USDT");
    assert(PionexExchange::toPionexSymbol("ethusdc") == "ETH_USDC");
    assert(PionexExchange::toPionexSymbol("BTC_USDT") == "BTC_USDT");
    assert(PionexExchange::toPionexSymbol("BTC") == "");
    assert(!PionexExchange::isSupportedSymbol("BTC"));
    assert(PionexExchange::isSupportedSymbol("SOLUSDT"));
    return 0;
}
