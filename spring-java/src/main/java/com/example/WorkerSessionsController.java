package com.example;

import org.springframework.http.ResponseEntity;
import org.springframework.security.core.Authentication;
import org.springframework.web.bind.annotation.GetMapping;
import org.springframework.web.bind.annotation.PostMapping;
import org.springframework.web.bind.annotation.RequestBody;
import org.springframework.web.bind.annotation.RequestMapping;
import org.springframework.web.bind.annotation.RestController;

import java.util.List;
import java.util.Map;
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
        List<BotConfig> activeConfigs = configs
                .findByActiveTrueAndUser_BitunixApiKeyEncryptedIsNotNullAndUser_BitunixApiSecretEncryptedIsNotNull();
        Map<Long, List<BotConfig>> activeByUser = activeConfigs.stream()
                .collect(Collectors.groupingBy(config -> config.getUser().getId()));
        List<WorkerSessionResponse> sessions = users
                .findByBitunixApiKeyEncryptedIsNotNullAndBitunixApiSecretEncryptedIsNotNull().stream()
                .map(user -> new WorkerSessionResponse(
                        user.getEmail(),
                        encryption.decrypt(user.getBitunixApiKeyEncrypted()),
                        encryption.decrypt(user.getBitunixApiSecretEncrypted()),
                        activeByUser.getOrDefault(user.getId(), List.of()).stream()
                                .map(config -> new BotConfigResponse(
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
                                .toList()))
                .toList();
        return ResponseEntity.ok(sessions);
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

    public record IndicatorStatus(String type, String label, String timeframe, Boolean evaluated,
                                  Boolean longPassed, Boolean shortPassed) {
    }
}
