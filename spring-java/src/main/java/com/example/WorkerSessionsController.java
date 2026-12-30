package com.example;

import org.springframework.http.ResponseEntity;
import org.springframework.security.core.Authentication;
import org.springframework.web.bind.annotation.GetMapping;
import org.springframework.web.bind.annotation.PostMapping;
import org.springframework.web.bind.annotation.RequestBody;
import org.springframework.web.bind.annotation.RequestMapping;
import org.springframework.web.bind.annotation.RestController;

import java.time.Instant;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.stream.Collectors;

@RestController
@RequestMapping("/api/v1/worker")
public class WorkerSessionsController {
    private final AppUserRepository users;
    private final BotConfigRepository configs;
    private final EncryptionService encryption;

    public WorkerSessionsController(AppUserRepository users, BotConfigRepository configs, EncryptionService encryption) {
        this.users = users;
        this.configs = configs;
        this.encryption = encryption;
    }

    @GetMapping("/sessions")
    public ResponseEntity<List<WorkerSessionResponse>> sessions() {
        List<BotConfig> monitoredConfigs = configs
                .findByUserIsNotNull()
                .stream()
                .filter(config -> shouldMonitorStrategy(config) && hasCredentialsForExchange(config))
                .toList();
        Map<Long, List<BotConfig>> configsByUser = monitoredConfigs.stream()
                .collect(Collectors.groupingBy(config -> config.getUser().getId()));
        List<WorkerSessionResponse> sessions = users
                .findWithExchangeCredentials().stream()
                .filter(user -> configsByUser.containsKey(user.getId()))
                .map(user -> {
                    List<BotConfig> userConfigs = configsByUser.get(user.getId());
                    boolean needsBitunix = userConfigs.stream()
                            .anyMatch(config -> "BITUNIX".equals(config.getExchange()));
                    boolean needsPionex = userConfigs.stream()
                            .anyMatch(config -> "PIONEX".equals(config.getExchange()));
                    return new WorkerSessionResponse(
                        user.getEmail(),
                        needsBitunix ? decryptIfPresent(user.getBitunixApiKeyEncrypted()) : "",
                        needsBitunix ? decryptIfPresent(user.getBitunixApiSecretEncrypted()) : "",
                        needsPionex ? decryptIfPresent(user.getPionexApiKeyEncrypted()) : "",
                        needsPionex ? decryptIfPresent(user.getPionexApiSecretEncrypted()) : "",
                        userConfigs.stream()
                                .map(config -> new BotConfigResponse(
                                        config.getExchange(),
                                        config.getSymbol(), config.isActive(),
                                        config.getPriceStepPercentage(), config.getTakeProfitPercentage(),
                                        config.getTradeQuantityForApi(),
                                        config.getLastLongEntryPrice(),
                                        config.getLastShortEntryPrice(),
                                        config.getLongTradeCount(),
                                        config.getShortTradeCount(),
                                        config.getLastLongPrice(),
                                        config.getLastShortPrice(),
                                        config.getLongEntryPrices(),
                                        config.getShortEntryPrices(),
                                        config.getLongEntrySequences(),
                                        config.getShortEntrySequences(),
                                        config.getLongTpFilledEntrySequences(),
                                        config.getShortTpFilledEntrySequences(),
                                        new BotConfigResponse.ParametersDto(
                                                config.getRsiPeriod(), config.getRsiOverbought(),
                                                config.getRsiOversold(), config.getTimeframe(),
                                                config.getTakeProfitPct(), config.getTradeQuantity(),
                                                config.getTakeProfitScope(),
                                                config.getTradingSide(),
                                                config.getRsiIndicators(), config.getHammerTimeframe(),
                                                config.getHammerIndicators(), config.getVolumeIndicators())))
                                .toList());
                })
                .toList();
        return ResponseEntity.ok(sessions);
    }

    private boolean hasCredentialsForExchange(BotConfig config) {
        AppUser user = config.getUser();
        return "PIONEX".equals(config.getExchange())
                ? user.getPionexApiKeyEncrypted() != null && user.getPionexApiSecretEncrypted() != null
                : user.getBitunixApiKeyEncrypted() != null && user.getBitunixApiSecretEncrypted() != null;
    }

    private String decryptIfPresent(String encryptedValue) {
        return encryptedValue == null ? "" : encryption.decrypt(encryptedValue);
    }

    @PostMapping("/sync-health")
    public ResponseEntity<Void> updateSyncHealth(@RequestBody SyncHealthUpdate request,
                                                 Authentication authentication) {
        if (request.email() == null || request.email().isBlank() ||
                request.symbol() == null || request.symbol().isBlank() ||
                request.positionsAvailable() == null || request.ordersAvailable() == null ||
                (request.positionsAvailable() && !validPositionCounts(
                        request.longPositionCount(), request.shortPositionCount())) ||
                (request.positionsAvailable() &&
                        !validActivePositionEntries(request.activePositionEntries())) ||
                (request.ordersAvailable() && (!validCount(request.pendingOrderCount()) ||
                        !validActiveTakeProfitOrders(request.activeTakeProfitOrders())))) {
            return ResponseEntity.badRequest().build();
        }

        if (!authentication.getAuthorities().stream()
                .anyMatch(authority -> authority.getAuthority().equals("ROLE_WORKER"))) {
            return ResponseEntity.status(403).build();
        }
        AppUser user = users.findByEmail(request.email()).orElse(null);
        if (user == null) return ResponseEntity.notFound().build();
        BotConfig config = configs.findByUserAndSymbol(user, request.symbol()).orElse(null);
        if (config == null) return ResponseEntity.notFound().build();

        config.setPositionSyncAvailable(request.positionsAvailable());
        if (request.positionsAvailable()) {
            config.setPositionSyncUpdatedAt(Instant.now());
            config.setLongPositionCount(request.longPositionCount());
            config.setShortPositionCount(request.shortPositionCount());
            config.setActivePositionEntries(request.activePositionEntries() == null
                    ? List.of()
                    : request.activePositionEntries().stream()
                            .map(entry -> Map.<String, Object>of(
                                    "direction", entry.direction(),
                                    "entrySequence", entry.entrySequence(),
                                    "price", entry.price()))
                            .toList());
        }
        config.setOrderSyncAvailable(request.ordersAvailable());
        if (request.ordersAvailable()) {
            config.setOrderSyncUpdatedAt(Instant.now());
            config.setPendingOrderCount(request.pendingOrderCount());
            config.setActiveTakeProfitOrders(request.activeTakeProfitOrders() == null
                    ? List.of()
                    : request.activeTakeProfitOrders().stream()
                            .map(order -> Map.<String, Object>of(
                                    "orderId", order.orderId(),
                                    "direction", order.direction(),
                                    "price", order.price()))
                            .toList());
        }
        config.markWorkerStateUpdate();
        configs.save(config);
        return ResponseEntity.noContent().build();
    }

    @PostMapping("/cycle-state")
    public ResponseEntity<Void> updateCycleState(@RequestBody CycleStateUpdate request,
                                                 Authentication authentication) {
        if (request.email() == null || request.email().isBlank() ||
                request.symbol() == null || request.symbol().isBlank() ||
                !validSideState(request.longLastEntryPrice(), request.longTradeCount()) ||
                !validSideState(request.shortLastEntryPrice(), request.shortTradeCount()) ||
                !validAverageEntryPrice(request.longAverageEntryPrice(), request.longTradeCount()) ||
                !validAverageEntryPrice(request.shortAverageEntryPrice(), request.shortTradeCount()) ||
                !validEntryPrices(request.longEntryPrices(), request.longTradeCount(),
                        request.longLastEntryPrice(), request.longEntrySequences(),
                        request.longTpFilledEntrySequences()) ||
                !validEntryPrices(request.shortEntryPrices(), request.shortTradeCount(),
                        request.shortLastEntryPrice(), request.shortEntrySequences(),
                        request.shortTpFilledEntrySequences()) ||
                !validEntrySequences(request.longEntrySequences(), request.longEntryPrices(),
                        request.longTradeCount()) ||
                !validEntrySequences(request.shortEntrySequences(), request.shortEntryPrices(),
                        request.shortTradeCount()) ||
                !validFilledSequences(request.longTpFilledEntrySequences(),
                        request.longEntrySequences()) ||
                !validFilledSequences(request.shortTpFilledEntrySequences(),
                        request.shortEntrySequences())) {
            return ResponseEntity.badRequest().build();
        }

        AppUser user = users.findByEmail(request.email()).orElse(null);
        if (user == null) return ResponseEntity.notFound().build();
        if (!authentication.getAuthorities().stream()
                .anyMatch(authority -> authority.getAuthority().equals("ROLE_WORKER"))) {
            return ResponseEntity.status(403).build();
        }
        BotConfig config = configs.findByUserAndSymbol(user, request.symbol()).orElse(null);
        if (config == null) return ResponseEntity.notFound().build();

        config.setLastLongEntryPrice(request.longLastEntryPrice());
        config.setLastShortEntryPrice(request.shortLastEntryPrice());
        config.setLongTradeCount(request.longTradeCount());
        config.setShortTradeCount(request.shortTradeCount());
        config.setLastLongPrice(request.longAverageEntryPrice());
        config.setLastShortPrice(request.shortAverageEntryPrice());
        config.setLongEntryPrices(request.longEntryPrices());
        config.setShortEntryPrices(request.shortEntryPrices());
        if (request.longEntrySequences() != null) {
            config.setLongEntrySequences(request.longEntrySequences());
        }
        if (request.shortEntrySequences() != null) {
            config.setShortEntrySequences(request.shortEntrySequences());
        }
        if (request.longTpFilledEntrySequences() != null) {
            config.setLongTpFilledEntrySequences(request.longTpFilledEntrySequences());
        }
        if (request.shortTpFilledEntrySequences() != null) {
            config.setShortTpFilledEntrySequences(request.shortTpFilledEntrySequences());
        }
        config.markWorkerStateUpdate();
        configs.save(config);
        return ResponseEntity.noContent().build();
    }

    @PostMapping("/indicator-state")
    public ResponseEntity<Void> updateIndicatorState(@RequestBody IndicatorStateUpdate request,
                                                     Authentication authentication) {
        if (request.email() == null || request.email().isBlank() ||
                request.symbol() == null || request.symbol().isBlank() ||
                request.indicators() == null || request.indicators().size() > 9 ||
                request.indicators().stream().anyMatch(status -> status == null ||
                        !validIndicatorStatus(status))) {
            return ResponseEntity.badRequest().build();
        }

        AppUser user = users.findByEmail(request.email()).orElse(null);
        if (user == null) return ResponseEntity.notFound().build();
        if (!authentication.getAuthorities().stream()
                .anyMatch(authority -> authority.getAuthority().equals("ROLE_WORKER"))) {
            return ResponseEntity.status(403).build();
        }
        BotConfig config = configs.findByUserAndSymbol(user, request.symbol()).orElse(null);
        if (config == null) return ResponseEntity.notFound().build();

        config.setIndicatorStatuses(request.indicators().stream()
                .map(status -> Map.<String, Object>of(
                        "type", status.type(),
                        "label", status.label(),
                        "timeframe", status.timeframe(),
                        "evaluated", status.evaluated(),
                        "long_passed", status.longPassed(),
                        "short_passed", status.shortPassed()))
                .toList());
        config.markWorkerStateUpdate();
        configs.save(config);
        return ResponseEntity.noContent().build();
    }

    private static boolean validIndicatorStatus(IndicatorStatus status) {
        return status.type() != null &&
                List.of("RSI", "VOLUME", "HAMMER").contains(status.type()) &&
                status.label() != null && !status.label().isBlank() && status.label().length() <= 80 &&
                status.timeframe() != null && !status.timeframe().isBlank() && status.timeframe().length() <= 20 &&
                status.evaluated() != null && status.longPassed() != null && status.shortPassed() != null;
    }

    static boolean shouldMonitorStrategy(BotConfig config) {
        return config.isActive() ||
                config.getLongTradeCount() > 0 || config.getShortTradeCount() > 0 ||
                (config.getLastLongEntryPrice() != null && config.getLastLongEntryPrice() > 0.0) ||
                (config.getLastShortEntryPrice() != null && config.getLastShortEntryPrice() > 0.0) ||
                !config.getLongEntryPrices().isEmpty() || !config.getShortEntryPrices().isEmpty() ||
                !config.getLongTpFilledEntrySequences().isEmpty() ||
                !config.getShortTpFilledEntrySequences().isEmpty();
    }

    private static boolean validPositionCounts(Integer longCount, Integer shortCount) {
        return validCount(longCount) && validCount(shortCount);
    }

    private static boolean validCount(Integer count) {
        return count != null && count >= 0 && count <= 10000;
    }

    private static boolean validActiveTakeProfitOrders(List<ActiveTakeProfitOrder> orders) {
        return orders == null || (orders.size() <= 10000 && orders.stream().allMatch(order ->
                order != null && order.orderId() != null && !order.orderId().isBlank() &&
                        order.orderId().length() <= 128 &&
                        order.direction() != null &&
                        List.of("LONG", "SHORT").contains(order.direction()) &&
                        order.price() != null && Double.isFinite(order.price()) && order.price() > 0.0));
    }

    private static boolean validActivePositionEntries(List<ActivePositionEntry> entries) {
        if (entries == null) return true;
        if (entries.size() > 10000) return false;
        Set<String> uniqueEntries = new HashSet<>();
        for (ActivePositionEntry entry : entries) {
            if (entry == null ||
                    entry.direction() == null ||
                    !List.of("LONG", "SHORT").contains(entry.direction()) ||
                    entry.entrySequence() == null || entry.entrySequence() <= 0 ||
                    entry.price() == null || !Double.isFinite(entry.price()) || entry.price() <= 0.0 ||
                    !uniqueEntries.add(entry.direction() + ":" + entry.entrySequence())) {
                return false;
            }
        }
        return true;
    }

    private static boolean validEntryPrices(List<Double> entryPrices, int tradeCount,
                                            double lastEntryPrice, List<Integer> sequences,
                                            List<Integer> filledSequences) {
        if (entryPrices == null || entryPrices.size() > tradeCount || entryPrices.size() > 10000) {
            return false;
        }
        if (entryPrices.stream().anyMatch(price -> price == null || !Double.isFinite(price) || price <= 0.0)) {
            return false;
        }
        if (entryPrices.isEmpty()) return true;
        if (sequences == null) {
            double latestRecordedPrice = entryPrices.get(entryPrices.size() - 1);
            return lastEntryPrice > 0.0 &&
                    Math.abs(latestRecordedPrice - lastEntryPrice) <=
                            Math.max(1e-8, lastEntryPrice * 1e-8);
        }
        if (sequences.size() != entryPrices.size()) return false;

        boolean hasUnfilledEntry = false;
        boolean lastPriceMatchesUnfilledEntry = false;
        for (int index = 0; index < entryPrices.size(); index++) {
            Integer sequence = sequences.get(index);
            if (sequence == null) return false;
            boolean filled = sequence > 0 && filledSequences != null &&
                    filledSequences.contains(sequence);
            if (!filled) {
                hasUnfilledEntry = true;
                lastPriceMatchesUnfilledEntry |= lastEntryPrice > 0.0 &&
                        Math.abs(entryPrices.get(index) - lastEntryPrice) <=
                                Math.max(1e-8, lastEntryPrice * 1e-8);
            }
        }
        return hasUnfilledEntry
                ? lastPriceMatchesUnfilledEntry
                : lastEntryPrice == 0.0;
    }

    private static boolean validEntrySequences(List<Integer> sequences, List<Double> entryPrices,
                                               int tradeCount) {
        if (sequences == null) return true;
        if (entryPrices == null || sequences.size() != entryPrices.size() || sequences.size() > 10000) {
            return false;
        }
        return sequences.stream().allMatch(sequence -> sequence != null &&
                sequence >= 0 && sequence <= tradeCount) &&
                sequences.stream().filter(sequence -> sequence != 0).distinct().count() ==
                        sequences.stream().filter(sequence -> sequence != 0).count();
    }

    private static boolean validFilledSequences(List<Integer> filledSequences, List<Integer> sequences) {
        if (filledSequences == null) return true;
        if (sequences == null || filledSequences.size() > 10000) return false;
        return filledSequences.stream().allMatch(sequence -> sequence != null && sequence > 0) &&
                filledSequences.stream().distinct().count() == filledSequences.size() &&
                sequences.containsAll(filledSequences);
    }

    private static boolean validSideState(Double lastEntryPrice, Integer tradeCount) {
        if (lastEntryPrice == null || tradeCount == null || !Double.isFinite(lastEntryPrice) ||
                lastEntryPrice < 0.0 || tradeCount < 0) {
            return false;
        }
        return tradeCount == 0 ? lastEntryPrice == 0.0 : true;
    }

    private static boolean validAverageEntryPrice(Double averageEntryPrice, Integer tradeCount) {
        if (averageEntryPrice == null || tradeCount == null || !Double.isFinite(averageEntryPrice) ||
                averageEntryPrice < 0.0) {
            return false;
        }
        return tradeCount == 0 ? averageEntryPrice == 0.0 : averageEntryPrice > 0.0;
    }

    public record CycleStateUpdate(String email, String symbol,
                                   Double longLastEntryPrice, Integer longTradeCount,
                                   Double shortLastEntryPrice, Integer shortTradeCount,
                                   Double longAverageEntryPrice, Double shortAverageEntryPrice,
                                   List<Double> longEntryPrices, List<Double> shortEntryPrices,
                                   List<Integer> longEntrySequences, List<Integer> shortEntrySequences,
                                   List<Integer> longTpFilledEntrySequences,
                                   List<Integer> shortTpFilledEntrySequences) {
    }

    public record IndicatorStateUpdate(String email, String symbol, List<IndicatorStatus> indicators) {
    }

    public record ActiveTakeProfitOrder(String orderId, String direction, Double price) {
    }

    public record ActivePositionEntry(String direction, Integer entrySequence, Double price) {
    }

    public record SyncHealthUpdate(String email, String symbol, Boolean positionsAvailable,
                                   Integer longPositionCount, Integer shortPositionCount,
                                   Boolean ordersAvailable, Integer pendingOrderCount,
                                   List<ActiveTakeProfitOrder> activeTakeProfitOrders,
                                   List<ActivePositionEntry> activePositionEntries) {
    }

    public record IndicatorStatus(String type, String label, String timeframe, Boolean evaluated,
                                  Boolean longPassed, Boolean shortPassed) {
    }
}
