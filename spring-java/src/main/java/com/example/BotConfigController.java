package com.example;

import org.springframework.http.ResponseEntity;
import org.springframework.web.bind.annotation.*;
import org.springframework.security.core.Authentication;

import java.util.List;
import java.util.stream.Collectors;

@RestController
@RequestMapping("/api/v1")
public class BotConfigController{

    private final BotConfigRepository repo;
    private final AppUserRepository users;

    public BotConfigController(BotConfigRepository repo, AppUserRepository users){
        this.repo = repo;
        this.users = users;
    }

    @GetMapping("/config/{symbol}") //getting of current settings of a particular asset
    public ResponseEntity<BotConfig> getConfig(@PathVariable String symbol){
        return repo.findBySymbol(symbol).map(ResponseEntity::ok)
                .orElse(ResponseEntity.notFound().build()); //if the symbol is not found in database
                                                            //then it returns the 404 error
    }

    @PutMapping("/config/{symbol}")
    public ResponseEntity<BotConfig> updateConfig(@PathVariable String symbol, @RequestBody BotConfig newConfig,
                                                  Authentication authentication){

        AppUser user = authentication.getAuthorities().stream().anyMatch(a -> a.getAuthority().equals("ROLE_USER"))
                ? users.findByEmail(authentication.getName()).orElseThrow()
                : null;
        String exchange = newConfig.getExchange();
        if (!exchange.equals("BITUNIX") && !exchange.equals("PIONEX")) {
            return ResponseEntity.badRequest().build();
        }
        if (exchange.equals("PIONEX")) {
            if (!"LONG".equals(newConfig.getTradingSide())) {
                return ResponseEntity.badRequest().build();
            }
            if (newConfig.isActive() && (user == null ||
                    user.getPionexApiKeyEncrypted() == null ||
                    user.getPionexApiSecretEncrypted() == null)) {
                return ResponseEntity.badRequest().build();
            }
        }
        BotConfig config = user == null ? repo.findBySymbol(symbol)
                .orElseGet(() -> {
            BotConfig fresh = new BotConfig();
            fresh.setSymbol(symbol);
            return fresh;
        }) : repo.findByUserAndSymbol(user, symbol).orElseGet(() -> {
            BotConfig fresh = new BotConfig();
            fresh.setSymbol(symbol);
            fresh.setUser(user);
            return fresh;
        });
        if (!config.getExchange().equals(exchange) && config.getUpdatedAt() != null &&
                (config.isActive() || config.getLongTradeCount() > 0 || config.getShortTradeCount() > 0 ||
                        !Boolean.TRUE.equals(config.getPositionSyncAvailable()) ||
                        !Boolean.TRUE.equals(config.getOrderSyncAvailable()) ||
                        (config.getLongPositionCount() != null && config.getLongPositionCount() > 0) ||
                        (config.getShortPositionCount() != null && config.getShortPositionCount() > 0) ||
                        (config.getPendingOrderCount() != null && config.getPendingOrderCount() > 0))) {
            return ResponseEntity.status(409).build();
        }

        config.setParameters(newConfig.getParameters());
        config.setActive(newConfig.isActive());
        config.setExchange(exchange);
        config.setPriceStepPercentage(newConfig.getPriceStepPercentage());
        config.setTakeProfitPercentage(newConfig.getTakeProfitPercentage());
        config.setTradeQuantityForApi(newConfig.getTradeQuantityForApi());

        return ResponseEntity.ok(repo.save(config));
    }

    @DeleteMapping("/config/{symbol}")
    public ResponseEntity<Void> deleteConfig(@PathVariable String symbol, Authentication authentication) {
        boolean isUser = authentication.getAuthorities().stream()
                .anyMatch(authority -> authority.getAuthority().equals("ROLE_USER"));
        if (!isUser) return ResponseEntity.status(403).build();

        AppUser user = users.findByEmail(authentication.getName()).orElseThrow();
        return repo.findByUserAndSymbol(user, symbol)
                .map(config -> {
                    repo.delete(config);
                    return ResponseEntity.noContent().<Void>build();
                })
                .orElseGet(() -> ResponseEntity.notFound().build());
    }

    @GetMapping("/configs")
    public ResponseEntity<List<BotConfig>> getUserConfigs(Authentication authentication) {
        AppUser user = users.findByEmail(authentication.getName()).orElseThrow();
        return ResponseEntity.ok(repo.findByUser(user));
    }

    @GetMapping("/configs/active")
    public ResponseEntity<List<BotConfigResponse>> getActiveConfigs(Authentication authentication) {
        boolean isUser = authentication.getAuthorities().stream()
                .anyMatch(authority -> authority.getAuthority().equals("ROLE_USER"));
        List<BotConfig> activeConfigs = isUser
                ? repo.findByUserAndActiveTrue(users.findByEmail(authentication.getName()).orElseThrow())
                : repo.findByActiveTrueAndUserIsNull();

        List<BotConfigResponse> responseList = activeConfigs.stream()
                .map(config -> new BotConfigResponse(
                        config.getExchange(),
                        config.getSymbol(),
                        config.isActive(),
                        config.getPriceStepPercentage(),
                        config.getTakeProfitPercentage(),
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
                                config.getRsiPeriod(),
                                config.getRsiOverbought(),
                                config.getRsiOversold(),
                                config.getTimeframe(),
                                config.getTakeProfitPct(),
                                config.getTradeQuantity(),
                                config.getTakeProfitScope(),
                                config.getTradingSide(),
                                config.getRsiIndicators(),
                                config.getHammerTimeframe(),
                                config.getHammerIndicators(),
                                config.getVolumeIndicators()
                        )
                ))
                .collect(Collectors.toList());

        return ResponseEntity.ok(responseList);
    }
}