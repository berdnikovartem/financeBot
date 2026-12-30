cmake_minimum_required(VERSION 3.16)
project(crypto_worker)

set(CMAKE_CXX_STANDARD 17)

find_package(OpenSSL REQUIRED)
find_package(libpqxx QUIET)
find_package(nlohmann_json REQUIRED)
find_package(CURL REQUIRED)

add_executable(crypto_worker
        src/main.cpp
        src/ConfigFetcher.cpp
        src/MarketAnalyzer.cpp
        src/Bitunix.cpp
        src/Pionex.cpp
        src/Bitunix.h
        src/Pionex.h
        src/TradingExchange.h
)

target_link_libraries(crypto_worker
        PRIVATE
        pqxx
        nlohmann_json::nlohmann_json
        CURL::libcurl
        OpenSSL::SSL
        OpenSSL::Crypto
)

include(CTest)
if(BUILD_TESTING)
    add_executable(market_analyzer_tests
            tests/MarketAnalyzerTests.cpp
            src/MarketAnalyzer.cpp
    )
    target_include_directories(market_analyzer_tests PRIVATE src)
    target_link_libraries(market_analyzer_tests
            PRIVATE
            nlohmann_json::nlohmann_json
            CURL::libcurl
    )
    add_test(NAME market_analyzer_tests COMMAND market_analyzer_tests)

    add_executable(trade_entry_state_tests
            tests/TradeEntryStateTests.cpp
    )
    target_include_directories(trade_entry_state_tests PRIVATE src)
    add_test(NAME trade_entry_state_tests COMMAND trade_entry_state_tests)

    add_executable(position_entry_fills_tests
            tests/PositionEntryFillsTests.cpp
    )
    target_include_directories(position_entry_fills_tests PRIVATE src)
    target_link_libraries(position_entry_fills_tests
            PRIVATE
            nlohmann_json::nlohmann_json
    )
    add_test(NAME position_entry_fills_tests COMMAND position_entry_fills_tests)

    add_executable(pending_take_profit_orders_tests
            tests/PendingTakeProfitOrdersTests.cpp
    )
    target_include_directories(pending_take_profit_orders_tests PRIVATE src)
    target_link_libraries(pending_take_profit_orders_tests
            PRIVATE
            nlohmann_json::nlohmann_json
    )
    add_test(NAME pending_take_profit_orders_tests COMMAND pending_take_profit_orders_tests)

    add_executable(cycle_take_profit_order_plan_tests
            tests/CycleTakeProfitOrderPlanTests.cpp
    )
    target_include_directories(cycle_take_profit_order_plan_tests PRIVATE src)
    target_link_libraries(cycle_take_profit_order_plan_tests
            PRIVATE
            nlohmann_json::nlohmann_json
    )
    add_test(NAME cycle_take_profit_order_plan_tests COMMAND cycle_take_profit_order_plan_tests)

    add_executable(pionex_exchange_tests
            tests/PionexExchangeTests.cpp
            src/Pionex.cpp
    )
    target_include_directories(pionex_exchange_tests PRIVATE src)
    target_link_libraries(pionex_exchange_tests
            PRIVATE
            nlohmann_json::nlohmann_json
            CURL::libcurl
            OpenSSL::Crypto
    )
    add_test(NAME pionex_exchange_tests COMMAND pionex_exchange_tests)
endif()