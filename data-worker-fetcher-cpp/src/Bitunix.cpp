#include "Bitunix.h"
#include "CycleTakeProfitOrderPlan.h"
#include "PendingTakeProfitOrders.h"

#include "Bitunix.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <chrono>
#include <cctype>
#include <iomanip>
#include <curl/curl.h>
#include <map>
#include <mutex>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace {
void waitForOrderDetailRateLimit() {
    using Clock = std::chrono::steady_clock;
    static std::mutex mutex;
    static Clock::time_point lastRequest{};
    std::lock_guard<std::mutex> lock(mutex);
    const auto earliestNextRequest = lastRequest + std::chrono::milliseconds(200);
    if (lastRequest.time_since_epoch().count() != 0 && Clock::now() < earliestNextRequest) {
        std::this_thread::sleep_until(earliestNextRequest);
    }
    lastRequest = Clock::now();
}

std::string hexEncode(const unsigned char* bytes, std::size_t length) {
    std::ostringstream result;
    result << std::hex << std::setfill('0');
    for (std::size_t i = 0; i < length; ++i) {
        result << std::setw(2) << static_cast<unsigned int>(bytes[i]);
    }
    return result.str();
}

std::string sha256Hex(const std::string& value) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char*>(value.data()), value.size(), digest);
    return hexEncode(digest, sizeof(digest));
}

std::string tradeTakeProfitClientId(const std::string& symbol,
                                    const std::string& positionId, int entrySequence) {
    return "fbtr" + sha256Hex(symbol + ":" + positionId + ":" +
                              std::to_string(entrySequence)).substr(0, 20);
}

std::string createNonce() {
    unsigned char bytes[16];
    if (RAND_bytes(bytes, sizeof(bytes)) != 1) {
        throw std::runtime_error("Could not generate Bitunix request nonce");
    }
    return hexEncode(bytes, sizeof(bytes));
}

std::string decimalString(double value, int precision) {
    std::ostringstream result;
    result << std::fixed << std::setprecision(precision) << value;
    std::string formatted = result.str();
    const std::size_t decimalPoint = formatted.find('.');
    if (decimalPoint != std::string::npos) {
        formatted.erase(formatted.find_last_not_of('0') + 1);
        if (formatted.back() == '.') formatted.pop_back();
    }
    return formatted;
}

double jsonNumber(const json& value) {
    return value.is_string() ? std::stod(value.get<std::string>()) : value.get<double>();
}

std::string jsonStringField(const json& object, const char* key) {
    if (!object.contains(key) || object[key].is_null()) return {};
    if (object[key].is_string()) return object[key].get<std::string>();
    if (object[key].is_number_unsigned()) return std::to_string(object[key].get<unsigned long long>());
    if (object[key].is_number_integer()) return std::to_string(object[key].get<long long>());
    return {};
}

std::string normalizePositionSide(const std::string& side) {
    if (side == "LONG" || side == "BUY") return "LONG";
    if (side == "SHORT" || side == "SELL") return "SHORT";
    return {};
}

double quantizeTakeProfit(double price, int precision, const std::string& positionSide) {
    const double scale = std::pow(10.0, precision);
    const double scaledPrice = price * scale;
    const double roundedPrice = positionSide == "LONG"
            ? std::ceil(scaledPrice - 1e-9)
            : std::floor(scaledPrice + 1e-9);
    return roundedPrice / scale;
}

size_t marketRulesWriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    static_cast<std::string*>(userp)->append(static_cast<char*>(contents), size * nmemb);
    return size * nmemb;
}

bool fetchSymbolRules(const std::string& symbol, int& basePrecision, int& quotePrecision,
                      double& minimumQuantity, double& maximumMarketQuantity) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        std::cerr << "[Bitunix] Could not initialize market-rules request" << std::endl;
        return false;
    }

    char* escapedSymbol = curl_easy_escape(curl, symbol.c_str(), static_cast<int>(symbol.size()));
    if (!escapedSymbol) {
        curl_easy_cleanup(curl);
        std::cerr << "[Bitunix] Could not encode symbol for market-rules request" << std::endl;
        return false;
    }
    const std::string url = std::string("https://fapi.bitunix.com/api/v1/futures/market/trading_pairs?symbols=") +
                            escapedSymbol;
    curl_free(escapedSymbol);

    std::string responseBody;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, marketRulesWriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &responseBody);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    const CURLcode result = curl_easy_perform(curl);
    long httpStatus = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpStatus);
    curl_easy_cleanup(curl);
    if (result != CURLE_OK || httpStatus != 200) {
        std::cerr << "[Bitunix] Could not fetch market rules for " << symbol << ": "
                  << (result == CURLE_OK ? "HTTP " + std::to_string(httpStatus) : curl_easy_strerror(result))
                  << std::endl;
        return false;
    }

    try {
        const auto response = json::parse(responseBody);
        if (response.value("code", -1) != 0 || !response.contains("data") ||
            !response["data"].is_array() || response["data"].empty()) {
            std::cerr << "[Bitunix] Invalid market-rules response for " << symbol << ": "
                      << responseBody << std::endl;
            return false;
        }
        const auto& rules = response["data"].front();
        if (rules.value("symbol", std::string()) != symbol ||
            !rules.contains("basePrecision") || !rules.contains("quotePrecision") ||
            !rules.contains("minTradeVolume") || !rules.contains("maxMarketOrderVolume")) {
            std::cerr << "[Bitunix] Market rules are incomplete for " << symbol << std::endl;
            return false;
        }
        basePrecision = rules.at("basePrecision").get<int>();
        quotePrecision = rules.at("quotePrecision").get<int>();
        minimumQuantity = jsonNumber(rules.at("minTradeVolume"));
        maximumMarketQuantity = jsonNumber(rules.at("maxMarketOrderVolume"));
        if (basePrecision < 0 || basePrecision > 15 || quotePrecision < 0 || quotePrecision > 15 ||
            minimumQuantity <= 0.0 || maximumMarketQuantity < minimumQuantity) {
            std::cerr << "[Bitunix] Invalid market rules for " << symbol << std::endl;
            return false;
        }
        return true;
    } catch (const std::exception& exception) {
        std::cerr << "[Bitunix] Could not parse market rules for " << symbol << ": "
                  << exception.what() << std::endl;
        return false;
    }
}

std::string bitunixSignature(const std::string& nonce, const std::string& timestamp,
                             const std::string& apiKey, const std::string& apiSecret,
                             const std::string& queryParameters, const std::string& body) {
    const std::string digest = sha256Hex(nonce + timestamp + apiKey + queryParameters + body);
    return sha256Hex(digest + apiSecret);
}

bool signedBitunixRequest(const std::string& apiKey, const std::string& apiSecret,
                          const std::string& method, const std::string& endpoint,
                          const std::map<std::string, std::string>& queryParameters,
                          const json& requestBody, json& response) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        std::cerr << "[Bitunix] Could not initialize authenticated request" << std::endl;
        return false;
    }

    std::ostringstream queryString;
    std::string canonicalQuery;
    bool first = true;
    for (const auto& [key, value] : queryParameters) {
        char* escapedValue = curl_easy_escape(curl, value.c_str(), static_cast<int>(value.size()));
        if (!escapedValue) {
            curl_easy_cleanup(curl);
            std::cerr << "[Bitunix] Could not encode request query parameter" << std::endl;
            return false;
        }
        if (!first) queryString << '&';
        queryString << key << '=' << escapedValue;
        curl_free(escapedValue);
        canonicalQuery += key + value;
        first = false;
    }

    const std::string body = method == "POST" ? requestBody.dump() : "";
    const std::string timestamp = std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    const std::string nonce = createNonce();
    const std::string signature = bitunixSignature(nonce, timestamp, apiKey, apiSecret, canonicalQuery, body);
    std::string url = endpoint;
    if (!queryParameters.empty()) url += "?" + queryString.str();

    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, ("api-key: " + apiKey).c_str());
    headers = curl_slist_append(headers, ("nonce: " + nonce).c_str());
    headers = curl_slist_append(headers, ("timestamp: " + timestamp).c_str());
    headers = curl_slist_append(headers, ("sign: " + signature).c_str());
    headers = curl_slist_append(headers, "Content-Type: application/json");

    std::string responseBody;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, marketRulesWriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &responseBody);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (method == "POST") {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
    }

    const CURLcode result = curl_easy_perform(curl);
    long httpStatus = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpStatus);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (result != CURLE_OK) {
        std::cerr << "[Bitunix] Authenticated request failed: " << curl_easy_strerror(result) << std::endl;
        return false;
    }
    try {
        response = json::parse(responseBody);
    } catch (const json::exception& exception) {
        std::cerr << "[Bitunix] Could not parse authenticated response (HTTP " << httpStatus
                  << "): " << exception.what() << std::endl;
        return false;
    }
    if (httpStatus < 200 || httpStatus >= 300 || response.value("code", -1) != 0) {
        std::cerr << "[Bitunix API Error] HTTP " << httpStatus << ": " << responseBody << std::endl;
        return false;
    }
    return true;
}
}

BitunixExchange::BitunixExchange(const std::string& key, const std::string& secret) 
    : apiKey(key), apiSecret(secret), baseUrl("https://fapi.bitunix.com") {}

BitunixExchange::BitunixExchange() {
    const char* api_key_env = std::getenv("MY_BITUNIX_API");
    const char* secret_key_env = std::getenv("MY_BITUNIX_SECURITY_KEY");

    baseUrl = "https://fapi.bitunix.com";

    // 2. Fallback check & assign to member variables
    if (api_key_env && secret_key_env) {
        this->apiKey = std::string(api_key_env);
        this->apiSecret = std::string(secret_key_env);
    } else {
        std::cerr << "[BitunixExchange] Warning: BITUNIX_API_KEY or BITUNIX_SECRET_KEY environment variable missing!" << std::endl;
    }
}

size_t BitunixExchange::WriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    ((std::string*)userp)->append((char*)contents, size * nmemb);
    return size * nmemb;
}

bool BitunixExchange::placeOrder(const std::string& symbol, const std::string& side,
                                 const std::string& positionSide, const std::string& tradeSide,
                                 double quantity, int entrySequence, double referencePrice,
                                 int* exchangeEntrySequence,
                                 double* executedQuantity, double* executedPrice) {
    if (apiKey.empty() || apiSecret.empty() || quantity <= 0.0 ||
        (tradeSide != "OPEN" && tradeSide != "CLOSE")) {
        std::cerr << "[Bitunix] Refusing order with missing credentials or invalid quantity" << std::endl;
        return false;
    }

    try {
        int basePrecision = 0;
        int quotePrecision = 0;
        double minimumQuantity = 0.0;
        double maximumMarketQuantity = 0.0;
        if (!fetchSymbolRules(symbol, basePrecision, quotePrecision, minimumQuantity, maximumMarketQuantity)) {
            return false;
        }
        const double quantityScale = std::pow(10.0, basePrecision);
        const double normalizedQuantity = std::round(quantity * quantityScale) / quantityScale;
        const double quantityTolerance = 1e-9 * std::max(1.0, std::abs(quantity));
        if (std::abs(quantity - normalizedQuantity) > quantityTolerance ||
            quantity < minimumQuantity || quantity > maximumMarketQuantity) {
            std::cerr << "[Bitunix] Refusing " << symbol << " order: quantity " << quantity
                      << " is outside market rules (min " << minimumQuantity << ", max "
                      << maximumMarketQuantity << ", precision " << basePrecision << ")" << std::endl;
            return false;
        }

        json requestBody = {
            {"symbol", symbol},
            {"qty", decimalString(normalizedQuantity, basePrecision)},
            {"side", side},
            {"tradeSide", tradeSide},
            {"orderType", "MARKET"}
        };
        if (tradeSide == "CLOSE") {
            requestBody["reduceOnly"] = true;
        }
        const std::string body = requestBody.dump();
        const auto now = std::chrono::system_clock::now();
        const auto timestamp = std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                now.time_since_epoch()).count());
        const std::string nonce = createNonce();
        const std::string signature = bitunixSignature(nonce, timestamp, apiKey, apiSecret, "", body);
        const std::string url = baseUrl + "/api/v1/futures/trade/place_order";

        CURL* curl = curl_easy_init();
        if (!curl) {
            std::cerr << "[Bitunix] Could not initialize order request" << std::endl;
            return false;
        }

        std::string responseBody;
        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, ("api-key: " + apiKey).c_str());
        headers = curl_slist_append(headers, ("nonce: " + nonce).c_str());
        headers = curl_slist_append(headers, ("timestamp: " + timestamp).c_str());
        headers = curl_slist_append(headers, ("sign: " + signature).c_str());
        headers = curl_slist_append(headers, "Content-Type: application/json");
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &responseBody);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

        const CURLcode result = curl_easy_perform(curl);
        long httpStatus = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpStatus);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        if (result != CURLE_OK) {
            std::cerr << "[Bitunix] Order request failed: " << curl_easy_strerror(result) << std::endl;
            return false;
        }

        try {
            const auto response = json::parse(responseBody);
            if (httpStatus >= 200 && httpStatus < 300 && response.value("code", -1) == 0 &&
                response.contains("data") && response["data"].is_object() &&
                response["data"].contains("orderId")) {
                std::cout << "[Bitunix] Order accepted: " << side << " " << positionSide << " "
                          << quantity << " " << symbol << std::endl;
                if (executedQuantity) *executedQuantity = quantity;
                if (executedPrice) *executedPrice = referencePrice;
                if (exchangeEntrySequence) *exchangeEntrySequence = entrySequence;
                return true;
            }
        } catch (const json::exception& exception) {
            std::cerr << "[Bitunix] Could not parse order response: " << exception.what()
                      << " (HTTP " << httpStatus << ")" << std::endl;
            return false;
        }
        std::cerr << "[Bitunix API Error] HTTP " << httpStatus << ": " << responseBody
                  << " | Request body: " << body << std::endl;
    } catch (const std::exception& exception) {
        std::cerr << "[Bitunix] Could not create signed order request: " << exception.what() << std::endl;
    }
    return false;
}

bool BitunixExchange::placeTradeTakeProfitLimit(const std::string& symbol,
                                                const BitunixPosition& position,
                                                double quantity, double targetPrice,
                                                int entrySequence) {
    if (apiKey.empty() || apiSecret.empty() || position.position_id.empty() ||
        (position.side != "LONG" && position.side != "SHORT") ||
        !std::isfinite(quantity) || quantity <= 0.0 ||
        !std::isfinite(targetPrice) || targetPrice <= 0.0 || entrySequence <= 0) {
        std::cerr << "[Bitunix] Refusing invalid standalone trade TP LIMIT for "
                  << symbol << std::endl;
        return false;
    }

    int basePrecision = 0;
    int quotePrecision = 0;
    double minimumQuantity = 0.0;
    double maximumMarketQuantity = 0.0;
    if (!fetchSymbolRules(symbol, basePrecision, quotePrecision, minimumQuantity, maximumMarketQuantity)) {
        return false;
    }
    const double quantityScale = std::pow(10.0, basePrecision);
    const double normalizedQuantity = std::round(quantity * quantityScale) / quantityScale;
    if (quantity < minimumQuantity || quantity > maximumMarketQuantity ||
        std::abs(quantity - normalizedQuantity) > 1e-9 * std::max(1.0, std::abs(quantity))) {
        std::cerr << "[Bitunix] Refusing trade TP LIMIT for " << symbol
                  << ": quantity " << quantity << " violates symbol rules." << std::endl;
        return false;
    }

    const std::string closeSide = position.side == "LONG" ? "SELL" : "BUY";
    const std::string limitPrice = decimalString(
            quantizeTakeProfit(targetPrice, quotePrecision, position.side), quotePrecision);
    const std::string clientId = tradeTakeProfitClientId(
            symbol, position.position_id, entrySequence);
    const json requestBody = {
        {"symbol", symbol},
        {"qty", decimalString(normalizedQuantity, basePrecision)},
        {"price", limitPrice},
        {"side", closeSide},
        {"tradeSide", "CLOSE"},
        {"positionId", position.position_id},
        {"orderType", "LIMIT"},
        {"effect", "GTC"},
        {"reduceOnly", true},
        {"clientId", clientId}
    };

    json response;
    if (!signedBitunixRequest(apiKey, apiSecret, "POST",
                              baseUrl + "/api/v1/futures/trade/place_order",
                              {}, requestBody, response)) {
        return false;
    }
    if (!response.contains("data") || !response["data"].is_object() ||
        !response["data"].contains("orderId")) {
        std::cerr << "[Bitunix] Exchange did not confirm standalone trade TP LIMIT for "
                  << symbol << std::endl;
        return false;
    }

    std::cout << "[Bitunix] Placed standalone trade TP LIMIT for " << symbol << " "
              << position.side << " qty " << requestBody["qty"] << " at " << limitPrice
              << " (clientId " << clientId << ")" << std::endl;
    return true;
}

bool BitunixExchange::getFilledTradeTakeProfitSequences(
        const std::string& symbol, const BitunixPosition& position,
        const std::vector<int>& entrySequences, std::unordered_set<int>& checkedSequences,
        std::vector<int>& filledSequences) {
    if (apiKey.empty() || apiSecret.empty() || position.position_id.empty() ||
        (position.side != "LONG" && position.side != "SHORT")) {
        std::cerr << "[Bitunix] Refusing trade TP status check with invalid position data for "
                  << symbol << std::endl;
        return false;
    }

    json pendingResponse;
    if (!signedBitunixRequest(apiKey, apiSecret, "GET",
                              baseUrl + "/api/v1/futures/trade/get_pending_orders",
                              {{"symbol", symbol}}, json::object(), pendingResponse)) {
        return false;
    }
    if (!pendingResponse.contains("data") || !pendingResponse["data"].is_object() ||
        !pendingResponse["data"].contains("orderList") ||
        !pendingResponse["data"]["orderList"].is_array()) {
        std::cerr << "[Bitunix] Pending orders response is missing its orderList for "
                  << symbol << " during trade TP status check." << std::endl;
        return false;
    }

    std::unordered_set<std::string> pendingClientIds;
    for (const auto& order : pendingResponse["data"]["orderList"]) {
        if (order.is_object()) {
            const std::string clientId = jsonStringField(order, "clientId");
            if (!clientId.empty()) pendingClientIds.insert(clientId);
        }
    }

    bool statusChecksComplete = true;
    for (const int sequence : entrySequences) {
        if (sequence <= 0 || checkedSequences.find(sequence) != checkedSequences.end()) continue;
        const std::string clientId = tradeTakeProfitClientId(
                symbol, position.position_id, sequence);
        if (pendingClientIds.find(clientId) != pendingClientIds.end()) continue;

        json detailResponse;
        waitForOrderDetailRateLimit();
        if (!signedBitunixRequest(apiKey, apiSecret, "GET",
                                  baseUrl + "/api/v1/futures/trade/get_order_detail",
                                  {{"clientId", clientId}}, json::object(), detailResponse)) {
            std::cerr << "[Bitunix] Could not verify trade TP status for " << symbol
                      << " entry sequence " << sequence << "." << std::endl;
            statusChecksComplete = false;
            continue;
        }
        if (!detailResponse.contains("data") || !detailResponse["data"].is_object()) {
            std::cerr << "[Bitunix] Trade TP detail response is invalid for " << symbol
                      << " entry sequence " << sequence << "." << std::endl;
            statusChecksComplete = false;
            continue;
        }

        const auto& order = detailResponse["data"];
        const std::string returnedClientId = jsonStringField(order, "clientId");
        if (!returnedClientId.empty() && returnedClientId != clientId) {
            std::cerr << "[Bitunix] Trade TP detail returned a different client ID for "
                      << symbol << " entry sequence " << sequence << "." << std::endl;
            statusChecksComplete = false;
            continue;
        }
        std::string status = jsonStringField(order, "status");
        if (status.empty()) status = jsonStringField(order, "orderStatus");
        std::transform(status.begin(), status.end(), status.begin(),
                       [](unsigned char character) { return static_cast<char>(std::toupper(character)); });
        if (status == "FILLED") {
            filledSequences.push_back(sequence);
            checkedSequences.insert(sequence);
        } else if (status == "CANCELED" || status == "CANCELLED" ||
                   status == "REJECTED" || status == "EXPIRED") {
            checkedSequences.insert(sequence);
        } else if (status.empty()) {
            std::cerr << "[Bitunix] Trade TP detail has no status for " << symbol
                      << " entry sequence " << sequence << "." << std::endl;
            statusChecksComplete = false;
        }
    }
    return statusChecksComplete;
}

bool BitunixExchange::getPendingPositions(const std::string& symbol,
                                         std::vector<BitunixPosition>& positions) {
    json response;
    const std::string endpoint = baseUrl + "/api/v1/futures/position/get_pending_positions";
    if (!signedBitunixRequest(apiKey, apiSecret, "GET", endpoint, {{"symbol", symbol}},
                              json::object(), response)) {
        return false;
    }
    if (!response.contains("data") || !response["data"].is_array()) {
        std::cerr << "[Bitunix] Pending positions response is missing its data array for "
                  << symbol << std::endl;
        return false;
    }

    std::vector<BitunixPosition> fetched;
    try {
        for (const auto& item : response["data"]) {
            if (!item.is_object()) {
                std::cerr << "[Bitunix] Ignoring non-object pending-position row for "
                          << symbol << std::endl;
                continue;
            }
            const std::string positionSymbol = jsonStringField(item, "symbol");
            if (!positionSymbol.empty() && positionSymbol != symbol) continue;

            BitunixPosition position;
            position.position_id = jsonStringField(item, "positionId");
            position.symbol = symbol;
            const std::string responseSide = jsonStringField(item, "side");
            const std::string responsePositionSide = jsonStringField(item, "positionSide");
            position.side = normalizePositionSide(responsePositionSide);
            if (position.side.empty()) position.side = normalizePositionSide(responseSide);
            if (position.side.empty()) {
                position.side = responseSide.empty() ? responsePositionSide : responseSide;
            }
            if (!item.contains("qty")) {
                std::cerr << "[Bitunix] Pending position for " << symbol
                          << " is missing qty; refusing to scan with unknown exposure." << std::endl;
                return false;
            }
            position.quantity = jsonNumber(item.at("qty"));
            if (!std::isfinite(position.quantity)) {
                std::cerr << "[Bitunix] Pending position for " << symbol
                          << " has a non-finite qty; refusing to scan." << std::endl;
                return false;
            }
            if (position.quantity <= 0.0) continue;

            const char* averagePriceField = item.contains("avgOpenPrice")
                    ? "avgOpenPrice" : item.contains("avgPrice") ? "avgPrice" : nullptr;
            if (!averagePriceField || position.position_id.empty() ||
                (position.side != "LONG" && position.side != "SHORT")) {
                std::cerr << "[Bitunix] Invalid open position for " << symbol
                          << " (positionId: " << (position.position_id.empty() ? "missing" : "present")
                          << ", side: " << (position.side.empty() ? "missing" : position.side)
                          << ", average price: " << (averagePriceField ? "present" : "missing")
                          << "); refusing to scan with unknown exposure." << std::endl;
                return false;
            }
            position.average_open_price = jsonNumber(item.at(averagePriceField));
            if (!std::isfinite(position.average_open_price) || position.average_open_price <= 0.0) {
                std::cerr << "[Bitunix] Open position for " << symbol
                          << " has an invalid average price; refusing to scan." << std::endl;
                return false;
            }
            fetched.push_back(std::move(position));
        }
    } catch (const std::exception& exception) {
        std::cerr << "[Bitunix] Could not parse pending positions for " << symbol << ": "
                  << exception.what() << std::endl;
        return false;
    }
    positions = std::move(fetched);
    return true;
}

bool BitunixExchange::getPositionEntryFills(const std::string& symbol,
                                           const BitunixPosition& position,
                                           const std::vector<int>&,
                                           std::vector<PositionEntryFill>& fills) {
    if (apiKey.empty() || apiSecret.empty() || position.position_id.empty() ||
        (position.side != "LONG" && position.side != "SHORT")) {
        std::cerr << "[Bitunix] Refusing entry-fill lookup with invalid position data for "
                  << symbol << std::endl;
        return false;
    }

    constexpr int pageSize = 100;
    constexpr int maximumTradeRows = 10000;
    json trades = json::array();
    int skip = 0;
    int total = -1;
    do {
        json response;
        if (!signedBitunixRequest(
                    apiKey, apiSecret, "GET",
                    baseUrl + "/api/v1/futures/trade/get_history_trades",
                    {{"limit", std::to_string(pageSize)},
                     {"positionId", position.position_id},
                     {"skip", std::to_string(skip)},
                     {"symbol", symbol}},
                    json::object(), response)) {
            std::cerr << "[Bitunix] Could not fetch entry fills for " << symbol
                      << " position " << position.position_id << "." << std::endl;
            return false;
        }
        if (!response.contains("data") || !response["data"].is_object() ||
            !response["data"].contains("tradeList") ||
            !response["data"]["tradeList"].is_array() ||
            !response["data"].contains("total")) {
            std::cerr << "[Bitunix] History-trades response is incomplete for "
                      << symbol << " position " << position.position_id << "." << std::endl;
            return false;
        }

        const auto& page = response["data"]["tradeList"];
        const auto& totalValue = response["data"]["total"];
        long long responseTotal = -1;
        if (totalValue.is_number_unsigned()) {
            const auto unsignedTotal = totalValue.get<unsigned long long>();
            if (unsignedTotal <= static_cast<unsigned long long>(maximumTradeRows)) {
                responseTotal = static_cast<long long>(unsignedTotal);
            }
        } else if (totalValue.is_number_integer()) {
            responseTotal = totalValue.get<long long>();
        }
        if (responseTotal < 0 || responseTotal > maximumTradeRows ||
            (total >= 0 && responseTotal != total) ||
            page.size() > static_cast<std::size_t>(pageSize) ||
            skip + static_cast<int>(page.size()) > responseTotal ||
            skip + static_cast<int>(page.size()) > maximumTradeRows) {
            std::cerr << "[Bitunix] History-trades pagination is inconsistent or exceeds the safe "
                      << "entry-fill limit for "
                      << symbol << "." << std::endl;
            return false;
        }
        total = static_cast<int>(responseTotal);
        for (const auto& trade : page) trades.push_back(trade);
        if (page.empty() && skip < total) {
            std::cerr << "[Bitunix] History-trades pagination stopped early for "
                      << symbol << "." << std::endl;
            return false;
        }
        skip += static_cast<int>(page.size());
    } while (skip < total);

    const std::string entrySide = position.side == "LONG" ? "BUY" : "SELL";
    if (!position_entry_fills::parse(trades, entrySide, fills)) {
        std::cerr << "[Bitunix] Could not safely parse entry fills for " << symbol
                  << " position " << position.position_id << "." << std::endl;
        return false;
    }
    return true;
}

bool BitunixExchange::getPendingOrderCount(const std::string& symbol, int& count) {
    json response;
    if (!signedBitunixRequest(apiKey, apiSecret, "GET",
                              baseUrl + "/api/v1/futures/trade/get_pending_orders",
                              {{"symbol", symbol}}, json::object(), response)) {
        return false;
    }
    if (!response.contains("data") || !response["data"].is_object() ||
        !response["data"].contains("orderList") ||
        !response["data"]["orderList"].is_array()) {
        std::cerr << "[Bitunix] Pending orders response is missing its orderList for "
                  << symbol << std::endl;
        return false;
    }
    count = static_cast<int>(response["data"]["orderList"].size());
    return true;
}

bool BitunixExchange::getPendingBotTakeProfitOrders(
        const std::string& symbol, std::vector<ActiveTakeProfitOrder>& orders,
        int& pendingOrderCount) {
    json response;
    if (!signedBitunixRequest(apiKey, apiSecret, "GET",
                              baseUrl + "/api/v1/futures/trade/get_pending_orders",
                              {{"symbol", symbol}}, json::object(), response)) {
        return false;
    }
    if (!response.contains("data") || !response["data"].is_object() ||
        !response["data"].contains("orderList") ||
        !response["data"]["orderList"].is_array()) {
        std::cerr << "[Bitunix] Pending orders response is missing its orderList for "
                  << symbol << std::endl;
        return false;
    }
    if (!pending_take_profit::parse(response["data"]["orderList"], symbol,
                                    orders, pendingOrderCount)) {
        std::cerr << "[Bitunix] Could not safely parse pending take-profit orders for "
                  << symbol << "; refusing to publish inferred chart levels." << std::endl;
        return false;
    }
    return true;
}

bool BitunixExchange::reconcileCycleTakeProfits(const std::string& symbol,
                                                const std::vector<BitunixPosition>& positions,
                                                double takeProfitPercentage,
                                                bool updateOpenPositionOrders,
                                                int* pendingOrderCount) {
    if (apiKey.empty() || apiSecret.empty() || !std::isfinite(takeProfitPercentage) ||
        takeProfitPercentage <= 0.0 || takeProfitPercentage >= 1.0) {
        std::cerr << "[Bitunix] Refusing invalid cycle take-profit configuration for "
                  << symbol << std::endl;
        return false;
    }

    int basePrecision = 0;
    int quotePrecision = 0;
    double minimumQuantity = 0.0;
    double maximumMarketQuantity = 0.0;
    if (!fetchSymbolRules(symbol, basePrecision, quotePrecision, minimumQuantity, maximumMarketQuantity)) {
        return false;
    }

    json pendingResponse;
    const std::string pendingEndpoint = baseUrl + "/api/v1/futures/trade/get_pending_orders";
    if (!signedBitunixRequest(apiKey, apiSecret, "GET", pendingEndpoint, {{"symbol", symbol}},
                              json::object(), pendingResponse)) {
        return false;
    }
    if (!pendingResponse.contains("data") || !pendingResponse["data"].is_object() ||
        !pendingResponse["data"].contains("orderList") ||
        !pendingResponse["data"]["orderList"].is_array()) {
        std::cerr << "[Bitunix] Pending orders response is missing its orderList for "
                  << symbol << std::endl;
        return false;
    }
    const auto& pendingOrders = pendingResponse["data"]["orderList"];
    if (pendingOrderCount) {
        *pendingOrderCount = static_cast<int>(pendingOrders.size());
    }
    std::vector<bool> managedOrderHandled(pendingOrders.size(), false);
    auto isManagedCycleOrder = [](const json& order) {
        const std::string clientId = order.value("clientId", std::string());
        return clientId.rfind("fbcy", 0) == 0;
    };
    auto cancelOrder = [&](const json& order) {
        const std::string orderId = order.value("orderId", std::string());
        if (orderId.empty()) {
            std::cerr << "[Bitunix] Cannot replace managed cycle TP without its orderId." << std::endl;
            return false;
        }
        const json cancelBody = {
            {"symbol", symbol},
            {"orderList", json::array({json{{"orderId", orderId}}})}
        };
        json cancelResponse;
        if (!signedBitunixRequest(apiKey, apiSecret, "POST",
                                  baseUrl + "/api/v1/futures/trade/cancel_orders",
                                  {}, cancelBody, cancelResponse)) {
            std::cerr << "[Bitunix] Failed to cancel stale cycle TP order " << orderId
                      << " for " << symbol << "." << std::endl;
            return false;
        }
        const auto& data = cancelResponse["data"];
        if (!data.is_object() || !data.contains("successList") || !data["successList"].is_array() ||
            std::none_of(data["successList"].begin(), data["successList"].end(),
                         [&orderId](const json& result) {
                             return result.value("orderId", std::string()) == orderId ||
                                    result.value("id", std::string()) == orderId;
                         })) {
            std::cerr << "[Bitunix] Bitunix did not confirm cancellation of cycle TP order "
                      << orderId << std::endl;
            return false;
        }
        return true;
    };
    auto prefixForPosition = [&symbol](const std::string& positionId) {
        return "fbcy" + sha256Hex(symbol + ":" + positionId).substr(0, 12) + "-";
    };

    bool success = true;
    for (const auto& position : positions) {
        if (position.position_id.empty() ||
            (position.side != "LONG" && position.side != "SHORT") ||
            !std::isfinite(position.quantity) || position.quantity < minimumQuantity ||
            !std::isfinite(position.average_open_price) || position.average_open_price <= 0.0) {
            std::cerr << "[Bitunix] Invalid position data while reconciling cycle TP for "
                      << symbol << std::endl;
            return false;
        }
        const double rawTarget = position.side == "LONG"
                ? position.average_open_price * (1.0 + takeProfitPercentage)
                : position.average_open_price * (1.0 - takeProfitPercentage);
        if (!std::isfinite(rawTarget) || rawTarget <= 0.0) {
            std::cerr << "[Bitunix] Invalid cycle TP price for " << symbol << std::endl;
            return false;
        }
        const std::string targetPrice = decimalString(
                quantizeTakeProfit(rawTarget, quotePrecision, position.side), quotePrecision);
        const double normalizedQuantity =
                std::round(position.quantity * std::pow(10.0, basePrecision)) /
                std::pow(10.0, basePrecision);
        const std::string quantity = decimalString(normalizedQuantity, basePrecision);
        const std::string closeSide = position.side == "LONG" ? "SELL" : "BUY";
        const std::string clientPrefix = prefixForPosition(position.position_id);
        if (!updateOpenPositionOrders) continue;
        const auto orderPlan = cycle_take_profit::planOrders(
                pendingOrders, clientPrefix, symbol, closeSide,
                normalizedQuantity, std::stod(targetPrice));
        for (const std::size_t index : orderPlan.managed_order_indexes) {
            managedOrderHandled[index] = true;
        }
        bool replacementReady = true;
        if (orderPlan.kept_order_index < 0) {
            for (const std::size_t index : orderPlan.managed_order_indexes) {
                if (!cancelOrder(pendingOrders[index])) {
                    success = false;
                    replacementReady = false;
                }
            }
        } else {
            for (const std::size_t index : orderPlan.managed_order_indexes) {
                if (static_cast<int>(index) != orderPlan.kept_order_index &&
                    !cancelOrder(pendingOrders[index])) {
                    success = false;
                }
            }
        }
        if (orderPlan.kept_order_index < 0 && replacementReady) {
            const std::string clientId = clientPrefix + createNonce().substr(0, 8);
            const json orderBody = {
                {"symbol", symbol},
                {"qty", quantity},
                {"price", targetPrice},
                {"side", closeSide},
                {"tradeSide", "CLOSE"},
                {"positionId", position.position_id},
                {"orderType", "LIMIT"},
                {"effect", "GTC"},
                {"reduceOnly", true},
                {"clientId", clientId}
            };
            json orderResponse;
            if (!signedBitunixRequest(apiKey, apiSecret, "POST",
                                      baseUrl + "/api/v1/futures/trade/place_order",
                                      {}, orderBody, orderResponse)) {
                std::cerr << "[Bitunix] Failed to place cycle TP for " << symbol << " "
                          << position.side << " position " << position.position_id
                          << " qty " << quantity << " at " << targetPrice << "."
                          << std::endl;
                return false;
            }
            std::cout << "[Bitunix] Placed cycle take-profit LIMIT for " << symbol << " "
                      << position.side << " qty " << quantity << " at " << targetPrice << std::endl;
        }
    }

    for (std::size_t index = 0; index < pendingOrders.size(); ++index) {
        if (!managedOrderHandled[index] && isManagedCycleOrder(pendingOrders[index])) {
            const std::string clientId = pendingOrders[index].value("clientId", std::string());
            const bool positionStillOpen = std::any_of(
                    positions.begin(), positions.end(),
                    [&prefixForPosition, &clientId](const BitunixPosition& position) {
                        return clientId.rfind(prefixForPosition(position.position_id), 0) == 0;
                    });
            if (!positionStillOpen && !cancelOrder(pendingOrders[index])) success = false;
        }
    }
    return success;
}

bool BitunixExchange::openLong(const std::string& symbol, double quantity) {
    // To open a Long, we BUY on the LONG position side
    return placeOrder(symbol, "BUY", "LONG", "OPEN", quantity, 0, 0.0,
                      nullptr, nullptr, nullptr);
}

bool BitunixExchange::closeLong(const std::string& symbol, double quantity) {
    // To close a Long, we SELL on the LONG position side
    return placeOrder(symbol, "SELL", "LONG", "CLOSE", quantity, 0, 0.0,
                      nullptr, nullptr, nullptr);
}

bool BitunixExchange::openShort(const std::string& symbol, double quantity) {
    // To open a Short, we SELL on the SHORT position side
    return placeOrder(symbol, "SELL", "SHORT", "OPEN", quantity, 0, 0.0,
                      nullptr, nullptr, nullptr);
}

bool BitunixExchange::closeShort(const std::string& symbol, double quantity) {
    // To close a Short, we BUY on the SHORT position side
    return placeOrder(symbol, "BUY", "SHORT", "CLOSE", quantity, 0, 0.0,
                      nullptr, nullptr, nullptr);
}