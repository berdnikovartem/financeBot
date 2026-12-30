#include "Pionex.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/sha.h>
#include <sstream>
#include <thread>
#include <curl/curl.h>

namespace {
using json = nlohmann::json;
const std::string pionexBaseUrl = "https://api.pionex.com";
std::mutex requestThrottleMutex;
std::chrono::steady_clock::time_point lastPrivateRequest{};

size_t writeCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    static_cast<std::string*>(userp)->append(static_cast<char*>(contents), size * nmemb);
    return size * nmemb;
}

std::string hexEncode(const unsigned char* data, std::size_t length) {
    std::ostringstream encoded;
    encoded << std::hex << std::setfill('0');
    for (std::size_t index = 0; index < length; ++index) {
        encoded << std::setw(2) << static_cast<unsigned int>(data[index]);
    }
    return encoded.str();
}

std::string sha256Hex(const std::string& value) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char*>(value.data()), value.size(), digest);
    return hexEncode(digest, sizeof(digest));
}

std::string hmacSha256Hex(const std::string& secret, const std::string& value) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digestLength = 0;
    if (!HMAC(EVP_sha256(), secret.data(), static_cast<int>(secret.size()),
              reinterpret_cast<const unsigned char*>(value.data()), value.size(),
              digest, &digestLength)) {
        return {};
    }
    return hexEncode(digest, digestLength);
}

std::string decimalString(double value) {
    std::ostringstream result;
    result << std::fixed << std::setprecision(8) << value;
    std::string formatted = result.str();
    formatted.erase(formatted.find_last_not_of('0') + 1);
    if (formatted.back() == '.') formatted.pop_back();
    return formatted;
}

bool numberField(const json& object, const char* field, double& value) {
    if (!object.contains(field) || object[field].is_null()) return false;
    try {
        if (object[field].is_string()) {
            const std::string text = object[field].get<std::string>();
            std::size_t parsedLength = 0;
            value = std::stod(text, &parsedLength);
            if (parsedLength != text.size()) return false;
        } else {
            value = object[field].get<double>();
        }
    } catch (const std::exception&) {
        return false;
    }
    return std::isfinite(value);
}

long long orderTimestamp(const json& order) {
    for (const char* field : {"updateTime", "createTime"}) {
        double value = 0.0;
        if (numberField(order, field, value) && value >= 0.0 &&
            value <= static_cast<double>(std::numeric_limits<long long>::max())) {
            return static_cast<long long>(value);
        }
    }
    return 0;
}

std::string stringField(const json& object, const char* field) {
    if (!object.contains(field) || object[field].is_null()) return {};
    if (object[field].is_string()) return object[field].get<std::string>();
    if (object[field].is_number_unsigned()) {
        return std::to_string(object[field].get<unsigned long long>());
    }
    if (object[field].is_number_integer()) {
        return std::to_string(object[field].get<long long>());
    }
    return {};
}

void logApiFailure(const json& response, const std::string& action) {
    std::cerr << "[Pionex API Error] " << action << " failed";
    if (response.contains("code")) std::cerr << " (" << stringField(response, "code") << ")";
    if (response.contains("message")) std::cerr << ": " << stringField(response, "message");
    std::cerr << std::endl;
}

std::string queryString(CURL* curl, const std::map<std::string, std::string>& query,
                        bool encodeValues) {
    std::ostringstream output;
    bool first = true;
    for (const auto& [key, value] : query) {
        if (!first) output << '&';
        first = false;
        output << key << '=';
        if (!encodeValues) {
            output << value;
            continue;
        }
        char* encoded = curl_easy_escape(curl, value.c_str(), static_cast<int>(value.size()));
        if (!encoded) return {};
        output << encoded;
        curl_free(encoded);
    }
    return output.str();
}
}

PionexExchange::PionexExchange(const std::string& key, const std::string& secret,
                               const std::string& strategyIdentity,
                               const std::string& strategySymbol)
        : apiKey(key), apiSecret(secret) {
    const std::string normalizedSymbol = toPionexSymbol(strategySymbol);
    orderIdPrefix = "FB" + sha256Hex(strategyIdentity + "|" + normalizedSymbol).substr(0, 12);
}

std::string PionexExchange::toPionexSymbol(const std::string& symbol) {
    if (symbol.find('_') != std::string::npos) {
        std::string normalized = symbol;
        std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                       [](unsigned char character) { return static_cast<char>(std::toupper(character)); });
        return normalized;
    }
    std::string normalized = symbol;
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                   [](unsigned char character) { return static_cast<char>(std::toupper(character)); });
    for (const std::string& quote : {"USDT", "USDC", "BUSD", "BTC", "ETH", "BNB"}) {
        if (normalized.size() > quote.size() &&
            normalized.compare(normalized.size() - quote.size(), quote.size(), quote) == 0) {
            return normalized.substr(0, normalized.size() - quote.size()) + "_" + quote;
        }
    }
    return {};
}

bool PionexExchange::isSupportedSymbol(const std::string& symbol) {
    return symbol.find('_') == std::string::npos && !toPionexSymbol(symbol).empty();
}

bool PionexExchange::request(const std::string& method, const std::string& path,
                             std::map<std::string, std::string> query,
                             const json& body, json& response) const {
    if (apiKey.empty() || apiSecret.empty()) {
        std::cerr << "[Pionex] Refusing private request because credentials are missing." << std::endl;
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(requestThrottleMutex);
        const auto earliestNextRequest = lastPrivateRequest + std::chrono::milliseconds(200);
        if (lastPrivateRequest.time_since_epoch().count() != 0 &&
            std::chrono::steady_clock::now() < earliestNextRequest) {
            std::this_thread::sleep_until(earliestNextRequest);
        }
        lastPrivateRequest = std::chrono::steady_clock::now();
    }
    CURL* curl = curl_easy_init();
    if (!curl) {
        std::cerr << "[Pionex] Could not initialize API request." << std::endl;
        return false;
    }

    const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    query["timestamp"] = std::to_string(nowMs);
    const std::string canonicalQuery = queryString(curl, query, false);
    const std::string encodedQuery = queryString(curl, query, true);
    if (canonicalQuery.empty() || encodedQuery.empty()) {
        curl_easy_cleanup(curl);
        std::cerr << "[Pionex] Could not encode API query." << std::endl;
        return false;
    }
    const std::string bodyText = method == "GET" ? "" : body.dump();
    const std::string signature = hmacSha256Hex(
            apiSecret, method + path + "?" + canonicalQuery + bodyText);
    if (signature.empty()) {
        curl_easy_cleanup(curl);
        std::cerr << "[Pionex] Could not sign API request." << std::endl;
        return false;
    }

    const std::string url = pionexBaseUrl + path + "?" + encodedQuery;
    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, ("PIONEX-KEY: " + apiKey).c_str());
    headers = curl_slist_append(headers, ("PIONEX-SIGNATURE: " + signature).c_str());
    headers = curl_slist_append(headers, "Content-Type: application/json");
    std::string responseText;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &responseText);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (method == "POST") {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, bodyText.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(bodyText.size()));
    } else if (method == "DELETE") {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, bodyText.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(bodyText.size()));
    }
    const CURLcode result = curl_easy_perform(curl);
    long httpStatus = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpStatus);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (result != CURLE_OK || httpStatus < 200 || httpStatus >= 300) {
        std::cerr << "[Pionex] " << method << " " << path << " request failed: "
                  << (result == CURLE_OK ? "HTTP " + std::to_string(httpStatus)
                                         : curl_easy_strerror(result)) << std::endl;
        return false;
    }
    try {
        response = json::parse(responseText);
        return response.is_object();
    } catch (const json::exception& exception) {
        std::cerr << "[Pionex] Could not parse API response: " << exception.what() << std::endl;
        return false;
    }
}

bool PionexExchange::getOrders(const std::string& symbol, const std::string& endpoint,
                               std::vector<json>& orders) const {
    const std::string apiSymbol = toPionexSymbol(symbol);
    if (apiSymbol.empty()) {
        std::cerr << "[Pionex] Unsupported spot symbol format: " << symbol << std::endl;
        return false;
    }
    json response;
    const std::string path = endpoint == "openOrders"
            ? "/api/v1/trade/openOrders" : "/api/v1/trade/allOrders";
    std::map<std::string, std::string> query{{"symbol", apiSymbol}};
    if (endpoint == "allOrders") query["limit"] = "200";
    if (!request("GET", path, query, json::object(), response)) return false;
    if (!response.value("result", false) || !response.contains("data") ||
        !response["data"].is_object() || !response["data"].contains("orders") ||
        !response["data"]["orders"].is_array()) {
        logApiFailure(response, "fetch " + endpoint + " for " + apiSymbol);
        return false;
    }
    orders = response["data"]["orders"].get<std::vector<json>>();
    return true;
}

bool PionexExchange::getOrderByClientId(const std::string& symbol,
                                        const std::string& clientOrderId,
                                        json& order, bool& found) const {
    const std::string apiSymbol = toPionexSymbol(symbol);
    json response;
    found = false;
    if (apiSymbol.empty() ||
        !request("GET", "/api/v1/trade/orderByClientOrderId",
                 {{"clientOrderId", clientOrderId}, {"symbol", apiSymbol}},
                 json::object(), response)) {
        return false;
    }
    if (!response.value("result", false)) {
        if (stringField(response, "code") == "TRADE_ORDER_NOT_FOUND") return true;
        logApiFailure(response, "lookup client order " + clientOrderId);
        return false;
    }
    if (!response.contains("data") || !response["data"].is_object()) {
        std::cerr << "[Pionex] Order lookup returned no order object." << std::endl;
        return false;
    }
    order = response["data"];
    found = true;
    return true;
}

bool PionexExchange::getOrderById(const std::string& symbol, const std::string& orderId,
                                  json& order) const {
    const std::string apiSymbol = toPionexSymbol(symbol);
    json response;
    if (apiSymbol.empty() ||
        !request("GET", "/api/v1/trade/order",
                 {{"orderId", orderId}, {"symbol", apiSymbol}}, json::object(), response)) {
        return false;
    }
    if (!response.value("result", false) || !response.contains("data") ||
        !response["data"].is_object()) {
        logApiFailure(response, "fetch order " + orderId);
        return false;
    }
    order = response["data"];
    return true;
}

bool PionexExchange::isBotOrder(const json& order) const {
    const std::string clientOrderId = stringField(order, "clientOrderId");
    return !orderIdPrefix.empty() && clientOrderId.rfind(orderIdPrefix, 0) == 0;
}

bool PionexExchange::isTakeProfitOrder(const json& order) const {
    if (!isBotOrder(order)) return false;
    const std::string clientOrderId = stringField(order, "clientOrderId");
    if (clientOrderId.size() <= orderIdPrefix.size()) return false;
    const char type = clientOrderId[orderIdPrefix.size()];
    return type == 'T' || type == 'C';
}

bool PionexExchange::cancelOrder(const std::string& symbol, const json& order) const {
    if (!isBotOrder(order)) {
        std::cerr << "[Pionex] Refusing to cancel an order not owned by this strategy." << std::endl;
        return false;
    }
    const std::string apiSymbol = toPionexSymbol(symbol);
    json response;
    if (!request("DELETE", "/api/v1/trade/order", {},
                 {{"orderId", order.value("orderId", json())}, {"symbol", apiSymbol}}, response)) {
        return false;
    }
    if (!response.value("result", false)) {
        logApiFailure(response, "cancel bot-owned order");
        return false;
    }
    return true;
}

bool PionexExchange::placeLimitSell(const std::string& symbol, double quantity, double price,
                                    const std::string& clientOrderId) const {
    if (!std::isfinite(quantity) || quantity <= 0.0 ||
        !std::isfinite(price) || price <= 0.0) {
        std::cerr << "[Pionex] Refusing invalid spot take-profit order." << std::endl;
        return false;
    }
    const std::string apiSymbol = toPionexSymbol(symbol);
    json response;
    if (apiSymbol.empty() ||
        !request("POST", "/api/v1/trade/order", {},
                 {{"clientOrderId", clientOrderId}, {"price", decimalString(price)},
                  {"side", "SELL"}, {"size", decimalString(quantity)},
                  {"symbol", apiSymbol}, {"type", "LIMIT"}}, response)) {
        return false;
    }
    if (!response.value("result", false) || !response.contains("data") ||
        !response["data"].is_object() || !response["data"].contains("orderId")) {
        logApiFailure(response, "place spot take-profit for " + apiSymbol);
        return false;
    }
    return true;
}

bool PionexExchange::placeOrder(const std::string& symbol, const std::string& side,
                                const std::string& positionSide, const std::string& tradeSide,
                                double quantity, int, double referencePrice,
                                int* exchangeEntrySequence,
                                double* executedQuantity, double* executedPrice) {
    if (side != "BUY" || positionSide != "LONG" || tradeSide != "OPEN" ||
        !std::isfinite(quantity) || quantity <= 0.0 ||
        !std::isfinite(referencePrice) || referencePrice <= 0.0) {
        std::cerr << "[Pionex] Spot supports long-only BUY entries; rejecting this order." << std::endl;
        return false;
    }
    const std::string apiSymbol = toPionexSymbol(symbol);
    if (apiSymbol.empty()) {
        std::cerr << "[Pionex] Unsupported spot symbol format: " << symbol << std::endl;
        return false;
    }
    std::vector<json> history;
    if (!getOrders(symbol, "allOrders", history)) return false;
    int latestSequence = 0;
    bool foundBotBuy = false;
    for (const auto& item : history) {
        if (!isBotOrder(item) || stringField(item, "side") != "BUY") continue;
        const std::string previousId = stringField(item, "clientOrderId");
        if (previousId.size() <= orderIdPrefix.size() + 1 ||
            previousId[orderIdPrefix.size()] != 'B') continue;
        try {
            foundBotBuy = true;
            latestSequence = std::max(latestSequence,
                    std::stoi(previousId.substr(orderIdPrefix.size() + 1)));
        } catch (const std::exception&) {
            return false;
        }
    }
    if (history.size() >= 200 && !foundBotBuy) {
        std::cerr << "[Pionex] Recent order history is truncated and contains no strategy sequence; "
                  << "refusing to risk a duplicate client order ID." << std::endl;
        return false;
    }
    if (latestSequence == std::numeric_limits<int>::max()) {
        std::cerr << "[Pionex] Strategy order sequence has reached its supported limit."
                  << std::endl;
        return false;
    }
    const int nextSequence = latestSequence + 1;
    const std::string clientOrderId = orderIdPrefix + "B" + std::to_string(nextSequence);
    json order;
    bool found = false;
    if (!getOrderByClientId(symbol, clientOrderId, order, found)) return false;
    if (found) {
        if (stringField(order, "status") != "CLOSED") {
            std::cerr << "[Pionex] Entry order " << clientOrderId
                      << " is not closed; refusing to duplicate it." << std::endl;
            return false;
        }
    } else {
        json response;
        const double quoteAmount = quantity * referencePrice;
        if (!std::isfinite(quoteAmount) ||
            !request("POST", "/api/v1/trade/order", {},
                     {{"amount", decimalString(quoteAmount)}, {"clientOrderId", clientOrderId},
                      {"side", "BUY"}, {"symbol", apiSymbol}, {"type", "MARKET"}}, response)) {
            return false;
        }
        if (!response.value("result", false) || !response.contains("data") ||
            !response["data"].is_object() || !response["data"].contains("orderId")) {
            logApiFailure(response, "place spot BUY for " + apiSymbol);
            return false;
        }
        if (!getOrderById(symbol, stringField(response["data"], "orderId"), order)) return false;
    }

    double filledQuantity = 0.0;
    double filledAmount = 0.0;
    if (stringField(order, "status") != "CLOSED" ||
        !numberField(order, "filledSize", filledQuantity) ||
        !numberField(order, "filledAmount", filledAmount) ||
        filledQuantity <= 0.0 || filledAmount <= 0.0) {
        std::cerr << "[Pionex] Spot BUY did not report a completed fill for " << apiSymbol
                  << "; entry is deferred until the order can be verified." << std::endl;
        return false;
    }
    double fee = 0.0;
    if (numberField(order, "fee", fee) && stringField(order, "feeCoin") == apiSymbol.substr(0, apiSymbol.find('_'))) {
        filledQuantity = std::max(0.0, filledQuantity - fee);
    }
    if (filledQuantity <= 0.0) {
        std::cerr << "[Pionex] Spot BUY fill was consumed by base-asset fees for "
                  << apiSymbol << "; entry was not accepted into strategy state." << std::endl;
        return false;
    }
    if (executedQuantity) *executedQuantity = filledQuantity;
    if (executedPrice) *executedPrice = filledAmount / filledQuantity;
    if (exchangeEntrySequence) *exchangeEntrySequence = nextSequence;
    std::cout << "[Pionex] Confirmed spot BUY fill for " << apiSymbol
              << " size " << filledQuantity << " average " << filledAmount / filledQuantity
              << std::endl;
    return true;
}

bool PionexExchange::placeTradeTakeProfitLimit(const std::string& symbol,
                                               const BitunixPosition& position,
                                               double quantity, double targetPrice,
                                               int entrySequence) {
    if (position.side != "LONG" || entrySequence <= 0) {
        std::cerr << "[Pionex] Spot take-profit is only supported for long entries." << std::endl;
        return false;
    }
    const std::string clientOrderId = orderIdPrefix + "T" + std::to_string(entrySequence);
    json order;
    bool found = false;
    if (!getOrderByClientId(symbol, clientOrderId, order, found)) return false;
    if (found) {
        if (stringField(order, "status") == "OPEN") {
            double existingPrice = 0.0;
            double existingSize = 0.0;
            if (!numberField(order, "price", existingPrice) ||
                !numberField(order, "size", existingSize)) return false;
            return std::abs(existingPrice - targetPrice) <= 1e-8 &&
                   std::abs(existingSize - quantity) <= 1e-8;
        }
        double filledSize = 0.0;
        double orderSize = 0.0;
        if (numberField(order, "filledSize", filledSize) &&
            numberField(order, "size", orderSize) && orderSize > 0.0 &&
            filledSize >= orderSize - 1e-8) return true;
        std::cerr << "[Pionex] Prior per-entry TP order is closed but not fully filled for "
                  << symbol << "; refusing to infer a replacement." << std::endl;
        return false;
    }
    return placeLimitSell(symbol, quantity, targetPrice, clientOrderId);
}

bool PionexExchange::getFilledTradeTakeProfitSequences(
        const std::string& symbol, const BitunixPosition& position,
        const std::vector<int>& entrySequences,
        std::unordered_set<int>& checkedSequences,
        std::vector<int>& filledSequences) {
    if (position.side != "LONG") return false;
    std::vector<int> newlyFilled;
    for (const int sequence : entrySequences) {
        if (sequence <= 0 || checkedSequences.find(sequence) != checkedSequences.end()) continue;
        json order;
        bool found = false;
        if (!getOrderByClientId(symbol, orderIdPrefix + "T" + std::to_string(sequence),
                                order, found)) return false;
        if (!found) {
            std::cerr << "[Pionex] Active grid entry has no matching bot take-profit order: "
                      << sequence << std::endl;
            return false;
        }
        if (stringField(order, "status") != "CLOSED") continue;
        double filledSize = 0.0;
        double orderSize = 0.0;
        if (!numberField(order, "filledSize", filledSize) ||
            !numberField(order, "size", orderSize) || orderSize <= 0.0) return false;
        checkedSequences.insert(sequence);
        if (filledSize >= orderSize - 1e-8) newlyFilled.push_back(sequence);
        else {
            std::cerr << "[Pionex] Per-entry TP " << sequence
                      << " closed partially; position sync requires manual review." << std::endl;
            return false;
        }
    }
    filledSequences = std::move(newlyFilled);
    return true;
}

bool PionexExchange::getPendingBotTakeProfitOrders(
        const std::string& symbol, std::vector<ActiveTakeProfitOrder>& orders,
        int& pendingOrderCount) {
    std::vector<json> openOrders;
    if (!getOrders(symbol, "openOrders", openOrders)) return false;
    std::vector<ActiveTakeProfitOrder> parsed;
    for (const auto& order : openOrders) {
        if (!isTakeProfitOrder(order) || stringField(order, "side") != "SELL") continue;
        double price = 0.0;
        if (!numberField(order, "price", price) || price <= 0.0) {
            std::cerr << "[Pionex] Ignoring a bot-owned open order with invalid price." << std::endl;
            return false;
        }
        parsed.push_back({stringField(order, "orderId"), "LONG", price});
    }
    orders = std::move(parsed);
    pendingOrderCount = static_cast<int>(orders.size());
    return true;
}

bool PionexExchange::getPendingOrderCount(const std::string& symbol, int& count) {
    std::vector<ActiveTakeProfitOrder> orders;
    return getPendingBotTakeProfitOrders(symbol, orders, count);
}

bool PionexExchange::getPendingPositions(const std::string& symbol,
                                         std::vector<BitunixPosition>& positions) {
    std::vector<json> orderHistory;
    if (!getOrders(symbol, "allOrders", orderHistory)) return false;
    if (orderHistory.size() >= 200 &&
        std::any_of(orderHistory.begin(), orderHistory.end(),
                    [this](const json& order) { return isBotOrder(order); })) {
        std::cerr << "[Pionex] Bot order history reached the API's 200-order page; "
                  << "refusing to infer spot inventory from a truncated history." << std::endl;
        return false;
    }

    const std::string apiSymbol = toPionexSymbol(symbol);
    const std::string baseAsset = apiSymbol.substr(0, apiSymbol.find('_'));
    std::vector<json> chronologicalHistory = orderHistory;
    std::stable_sort(chronologicalHistory.begin(), chronologicalHistory.end(),
                     [](const json& left, const json& right) {
                         return orderTimestamp(left) < orderTimestamp(right);
                     });
    double purchasedQuantity = 0.0;
    double purchasedNotional = 0.0;
    double soldQuantity = 0.0;
    int latestEntrySequence = 0;
    for (const auto& order : chronologicalHistory) {
        if (!isBotOrder(order)) continue;
        const std::string clientOrderId = stringField(order, "clientOrderId");
        double filledSize = 0.0;
        double filledAmount = 0.0;
        if (!numberField(order, "filledSize", filledSize) || filledSize < 0.0) return false;
        if (stringField(order, "side") == "BUY") {
            if (!numberField(order, "filledAmount", filledAmount) || filledAmount < 0.0) return false;
            double fee = 0.0;
            if (numberField(order, "fee", fee) && stringField(order, "feeCoin") == baseAsset) {
                filledSize = std::max(0.0, filledSize - fee);
            }
            purchasedQuantity += filledSize;
            purchasedNotional += filledAmount;
            if (clientOrderId.size() > orderIdPrefix.size() + 1 &&
                clientOrderId[orderIdPrefix.size()] == 'B') {
                try {
                    latestEntrySequence = std::max(latestEntrySequence,
                            std::stoi(clientOrderId.substr(orderIdPrefix.size() + 1)));
                } catch (const std::exception&) {
                    return false;
                }
            }
        } else if (stringField(order, "side") == "SELL" && isTakeProfitOrder(order)) {
            double fee = 0.0;
            if (numberField(order, "fee", fee) && stringField(order, "feeCoin") == baseAsset) {
                filledSize += fee;
            }
            soldQuantity += filledSize;
            if (purchasedQuantity - soldQuantity < -1e-8) {
                std::cerr << "[Pionex] Bot-owned spot sells exceed recorded buys for "
                          << symbol << "; refusing to trade." << std::endl;
                return false;
            }
            if (purchasedQuantity - soldQuantity <= 1e-8) {
                purchasedQuantity = 0.0;
                purchasedNotional = 0.0;
                soldQuantity = 0.0;
                latestEntrySequence = 0;
            }
        }
    }
    if (!std::isfinite(purchasedQuantity) || !std::isfinite(purchasedNotional) ||
        !std::isfinite(soldQuantity)) return false;
    const double netQuantity = purchasedQuantity - soldQuantity;
    std::vector<BitunixPosition> fetched;
    if (netQuantity > 1e-10) {
        if (purchasedQuantity <= 0.0 || purchasedNotional <= 0.0) {
            std::cerr << "[Pionex] Could not reconcile bot-owned spot inventory for "
                      << symbol << std::endl;
            return false;
        }
        fetched.push_back({"PIONEX-CYCLE-" + std::to_string(latestEntrySequence),
                           symbol, "LONG", netQuantity,
                           purchasedNotional / purchasedQuantity});
    }
    positions = std::move(fetched);
    return true;
}

bool PionexExchange::getPositionEntryFills(const std::string& symbol,
                                           const BitunixPosition& position,
                                           const std::vector<int>& entrySequences,
                                           std::vector<PositionEntryFill>& fills) {
    if (position.side != "LONG") return false;
    std::vector<json> history;
    if (!getOrders(symbol, "allOrders", history)) return false;
    if (history.size() >= 200 &&
        std::any_of(history.begin(), history.end(),
                    [this](const json& order) { return isBotOrder(order); })) {
        std::cerr << "[Pionex] Bot order history is truncated; refusing to restore incomplete entries."
                  << std::endl;
        return false;
    }
    std::unordered_set<int> requestedSequences;
    bool reconstructCurrentCycle = entrySequences.empty() ||
            std::any_of(entrySequences.begin(), entrySequences.end(),
                        [](int sequence) { return sequence <= 0; });
    for (const int sequence : entrySequences) {
        if (sequence > 0) requestedSequences.insert(sequence);
    }

    std::vector<json> chronologicalHistory = history;
    std::stable_sort(chronologicalHistory.begin(), chronologicalHistory.end(),
                     [](const json& left, const json& right) {
                         return orderTimestamp(left) < orderTimestamp(right);
                     });
    std::vector<json> currentCycleBuys;
    double cycleQuantity = 0.0;
    const std::string apiSymbol = toPionexSymbol(symbol);
    const std::string baseAsset = apiSymbol.substr(0, apiSymbol.find('_'));
    for (const auto& order : chronologicalHistory) {
        if (!isBotOrder(order)) continue;
        double filledSize = 0.0;
        if (!numberField(order, "filledSize", filledSize)) return false;
        if (stringField(order, "side") == "BUY") {
            double fee = 0.0;
            if (numberField(order, "fee", fee) && stringField(order, "feeCoin") == baseAsset) {
                filledSize = std::max(0.0, filledSize - fee);
            }
            currentCycleBuys.push_back(order);
            cycleQuantity += filledSize;
        } else if (stringField(order, "side") == "SELL" && isTakeProfitOrder(order)) {
            double fee = 0.0;
            if (numberField(order, "fee", fee) && stringField(order, "feeCoin") == baseAsset) {
                filledSize += fee;
            }
            cycleQuantity -= filledSize;
            if (cycleQuantity <= 1e-8) {
                cycleQuantity = 0.0;
                currentCycleBuys.clear();
            }
        }
    }
    if (!reconstructCurrentCycle) {
        for (const int sequence : requestedSequences) {
            const bool foundInCurrentCycle = std::any_of(
                    currentCycleBuys.begin(), currentCycleBuys.end(),
                    [this, sequence](const json& order) {
                        const std::string clientOrderId = stringField(order, "clientOrderId");
                        if (clientOrderId.size() <= orderIdPrefix.size() + 1 ||
                            clientOrderId[orderIdPrefix.size()] != 'B') return false;
                        try {
                            return std::stoi(clientOrderId.substr(orderIdPrefix.size() + 1)) == sequence;
                        } catch (const std::exception&) {
                            return false;
                        }
                    });
            if (!foundInCurrentCycle) {
                reconstructCurrentCycle = true;
                break;
            }
        }
    }
    std::vector<std::pair<int, PositionEntryFill>> ordered;
    for (const auto& order : history) {
        const std::string clientOrderId = stringField(order, "clientOrderId");
        if (!isBotOrder(order) || stringField(order, "side") != "BUY" ||
            clientOrderId.size() <= orderIdPrefix.size() + 1 ||
            clientOrderId[orderIdPrefix.size()] != 'B') continue;
        double filledSize = 0.0;
        double filledAmount = 0.0;
        if (!numberField(order, "filledSize", filledSize) ||
            !numberField(order, "filledAmount", filledAmount)) return false;
        if (filledSize <= 0.0 || filledAmount <= 0.0) continue;
        double fee = 0.0;
        if (numberField(order, "fee", fee) && stringField(order, "feeCoin") == baseAsset) {
            filledSize = std::max(0.0, filledSize - fee);
        }
        if (filledSize <= 0.0) continue;
        try {
            const int sequence = std::stoi(clientOrderId.substr(orderIdPrefix.size() + 1));
            if (reconstructCurrentCycle) {
                const bool current = std::any_of(currentCycleBuys.begin(), currentCycleBuys.end(),
                        [&clientOrderId](const json& currentOrder) {
                            return stringField(currentOrder, "clientOrderId") == clientOrderId;
                        });
                if (!current) continue;
            } else if (requestedSequences.find(sequence) == requestedSequences.end()) {
                continue;
            }
            ordered.push_back({sequence, {stringField(order, "orderId"),
                                          filledAmount / filledSize, sequence}});
        } catch (const std::exception&) {
            return false;
        }
    }
    std::sort(ordered.begin(), ordered.end(), [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    std::vector<PositionEntryFill> result;
    result.reserve(ordered.size());
    for (const auto& [sequence, fill] : ordered) {
        (void)sequence;
        result.push_back(fill);
    }
    fills = std::move(result);
    return true;
}

bool PionexExchange::reconcileCycleTakeProfits(
        const std::string& symbol, const std::vector<BitunixPosition>& positions,
        double takeProfitPercentage, bool updateOpenPositionOrders, int* pendingOrderCount) {
    if (!std::isfinite(takeProfitPercentage) ||
        takeProfitPercentage <= 0.0 || takeProfitPercentage >= 1.0) {
        std::cerr << "[Pionex] Refusing invalid cycle TP percentage for " << symbol << std::endl;
        return false;
    }
    std::vector<json> openOrders;
    std::vector<json> history;
    if (!getOrders(symbol, "openOrders", openOrders) ||
        !getOrders(symbol, "allOrders", history)) return false;
    std::vector<json> managedCycleOrders;
    for (const auto& order : openOrders) {
        if (isBotOrder(order) && stringField(order, "side") == "SELL" &&
            stringField(order, "clientOrderId").substr(orderIdPrefix.size(), 1) == "C") {
            managedCycleOrders.push_back(order);
        }
    }
    if (pendingOrderCount) {
        std::vector<ActiveTakeProfitOrder> pending;
        int count = 0;
        if (!getPendingBotTakeProfitOrders(symbol, pending, count)) return false;
        *pendingOrderCount = count;
    }
    if (positions.empty()) {
        if (!updateOpenPositionOrders) return true;
        for (const auto& order : managedCycleOrders) {
            if (!cancelOrder(symbol, order)) return false;
        }
        return true;
    }
    if (positions.size() != 1 || positions.front().side != "LONG") {
        std::cerr << "[Pionex] Spot cycle TP requires exactly one long position for "
                  << symbol << std::endl;
        return false;
    }

    const BitunixPosition& position = positions.front();
    const double targetPrice = position.average_open_price * (1.0 + takeProfitPercentage);
    for (const auto& order : managedCycleOrders) {
        double price = 0.0;
        double size = 0.0;
        double filledSize = 0.0;
        if (!numberField(order, "price", price) ||
            !numberField(order, "size", size) ||
            !numberField(order, "filledSize", filledSize)) return false;
        const double remainingSize = size - filledSize;
        if (std::abs(price - targetPrice) <= 1e-8 &&
            std::abs(remainingSize - position.quantity) <= 1e-8) {
            return true;
        }
    }
    if (!updateOpenPositionOrders && !managedCycleOrders.empty()) return true;
    for (const auto& order : managedCycleOrders) {
        if (!cancelOrder(symbol, order)) return false;
    }
    if (position.quantity <= 0.0 || targetPrice <= 0.0) return false;

    int latestEntrySequence = 0;
    for (const auto& order : history) {
        if (!isBotOrder(order) || stringField(order, "side") != "BUY") continue;
        const std::string clientOrderId = stringField(order, "clientOrderId");
        if (clientOrderId.size() <= orderIdPrefix.size() + 1 ||
            clientOrderId[orderIdPrefix.size()] != 'B') continue;
        try {
            latestEntrySequence = std::max(latestEntrySequence,
                    std::stoi(clientOrderId.substr(orderIdPrefix.size() + 1)));
        } catch (const std::exception&) {
            return false;
        }
    }
    const auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    const std::string clientOrderId = orderIdPrefix + "C" +
            std::to_string(latestEntrySequence) + "-" + std::to_string(timestamp);
    if (!placeLimitSell(symbol, position.quantity, targetPrice, clientOrderId)) return false;
    return true;
}

bool PionexExchange::openLong(const std::string&, double) {
    std::cerr << "[Pionex] Use the strategy entry path to create an idempotent spot BUY." << std::endl;
    return false;
}

bool PionexExchange::closeLong(const std::string& symbol, double quantity) {
    const std::string apiSymbol = toPionexSymbol(symbol);
    if (apiSymbol.empty() || !std::isfinite(quantity) || quantity <= 0.0) return false;
    json response;
    const std::string clientOrderId = orderIdPrefix + "X" +
            std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
    if (!request("POST", "/api/v1/trade/order", {},
                 {{"clientOrderId", clientOrderId}, {"side", "SELL"},
                  {"size", decimalString(quantity)}, {"symbol", apiSymbol},
                  {"type", "MARKET"}}, response)) return false;
    if (!response.value("result", false)) {
        logApiFailure(response, "close spot long for " + apiSymbol);
        return false;
    }
    return true;
}

bool PionexExchange::openShort(const std::string&, double) {
    std::cerr << "[Pionex] Spot does not support opening short positions." << std::endl;
    return false;
}

bool PionexExchange::closeShort(const std::string&, double) {
    std::cerr << "[Pionex] Spot does not support closing short positions." << std::endl;
    return false;
}
