package com.example;

import org.junit.jupiter.api.Test;
import org.springframework.security.authentication.UsernamePasswordAuthenticationToken;
import org.springframework.security.core.authority.SimpleGrantedAuthority;

import java.util.List;
import java.util.Map;
import java.util.Optional;

import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertSame;
import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertNotNull;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.when;

class BotConfigControllerTests {

    @Test
    void activePionexStrategyRequiresLongOnlyAndSavedPionexCredentials() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        BotConfigController controller = new BotConfigController(configs, users);
        var authentication = new UsernamePasswordAuthenticationToken(
                user.getEmail(), null, List.of(new SimpleGrantedAuthority("ROLE_USER")));

        BotConfig request = new BotConfig();
        request.setExchange("PIONEX");
        request.setActive(true);
        request.setParameters(Map.of("trading_side", "LONG"));

        var response = controller.updateConfig("BTCUSDT", request, authentication);

        assertEquals(400, response.getStatusCode().value());
        verify(configs, org.mockito.Mockito.never()).save(org.mockito.ArgumentMatchers.any(BotConfig.class));
    }

    @Test
    void activePionexStrategyRejectsShortSideEvenWhenCredentialsExist() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        user.setPionexApiKeyEncrypted("encrypted-key");
        user.setPionexApiSecretEncrypted("encrypted-secret");
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        BotConfigController controller = new BotConfigController(configs, users);
        var authentication = new UsernamePasswordAuthenticationToken(
                user.getEmail(), null, List.of(new SimpleGrantedAuthority("ROLE_USER")));

        BotConfig request = new BotConfig();
        request.setExchange("PIONEX");
        request.setActive(true);
        request.setParameters(Map.of("trading_side", "SHORT"));

        var response = controller.updateConfig("BTCUSDT", request, authentication);

        assertEquals(400, response.getStatusCode().value());
        verify(configs, org.mockito.Mockito.never()).save(org.mockito.ArgumentMatchers.any(BotConfig.class));
    }

    @Test
    void activeLongOnlyPionexStrategySavesWhenCredentialsAreConfigured() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        user.setPionexApiKeyEncrypted("encrypted-key");
        user.setPionexApiSecretEncrypted("encrypted-secret");
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        when(configs.findByUserAndSymbol(user, "BTCUSDT")).thenReturn(Optional.empty());
        when(configs.save(org.mockito.ArgumentMatchers.any(BotConfig.class)))
                .thenAnswer(invocation -> invocation.getArgument(0));
        BotConfigController controller = new BotConfigController(configs, users);
        var authentication = new UsernamePasswordAuthenticationToken(
                user.getEmail(), null, List.of(new SimpleGrantedAuthority("ROLE_USER")));

        BotConfig request = new BotConfig();
        request.setExchange("PIONEX");
        request.setActive(true);
        request.setParameters(Map.of("trading_side", "LONG"));

        var response = controller.updateConfig("BTCUSDT", request, authentication);

        assertEquals(200, response.getStatusCode().value());
        assertEquals("PIONEX", response.getBody().getExchange());
        assertEquals("BTCUSDT", response.getBody().getSymbol());
    }

    @Test
    void takeProfitScopeDefaultsToCycleAndAcceptsPerTrade() {
        BotConfig config = new BotConfig();
        assertEquals("CYCLE", config.getTakeProfitScope());

        config.setParameters(Map.of("take_profit_scope", "TRADE"));
        assertEquals("TRADE", config.getTakeProfitScope());
    }

    @Test
    void tradingSideDefaultsToBothAndReturnsConfiguredSide() {
        BotConfig config = new BotConfig();
        assertEquals("BOTH", config.getTradingSide());

        config.setParameters(Map.of("trading_side", "LONG"));
        assertEquals("LONG", config.getTradingSide());

        config.setParameters(Map.of("trading_side", "SHORT"));
        assertEquals("SHORT", config.getTradingSide());
    }

    @Test
    void invalidTradingSideFailsClosed() {
        BotConfig config = new BotConfig();
        config.setParameters(Map.of("trading_side", "long"));
        assertEquals("INVALID", config.getTradingSide());
    }

    @Test
    void userConfigListIncludesPausedStrategiesOwnedByCurrentUser() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        BotConfig pausedConfig = new BotConfig();
        pausedConfig.setSymbol("BTCUSDT");
        pausedConfig.setActive(false);
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        when(configs.findByUser(user)).thenReturn(List.of(pausedConfig));

        BotConfigController controller = new BotConfigController(configs, users);
        var authentication = new UsernamePasswordAuthenticationToken(
                user.getEmail(), null, List.of(new SimpleGrantedAuthority("ROLE_USER")));

        var response = controller.getUserConfigs(authentication);

        assertEquals(200, response.getStatusCode().value());
        assertSame(pausedConfig, response.getBody().get(0));
        assertFalse(response.getBody().get(0).isActive());
        verify(configs).findByUser(user);
    }

    @Test
    void activeConfigListForUserDoesNotReturnAnotherUsersOrLegacyConfigs() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        when(configs.findByUserAndActiveTrue(user)).thenReturn(List.of());

        BotConfigController controller = new BotConfigController(configs, users);
        var authentication = new UsernamePasswordAuthenticationToken(
                user.getEmail(), null, List.of(new SimpleGrantedAuthority("ROLE_USER")));

        var response = controller.getActiveConfigs(authentication);

        assertEquals(200, response.getStatusCode().value());
        assertEquals(List.of(), response.getBody());
        verify(configs).findByUserAndActiveTrue(user);
    }

    @Test
    void activeConfigResponseIncludesConfiguredTradingSide() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        BotConfig config = new BotConfig();
        config.setSymbol("SOLUSDT");
        config.setParameters(Map.of("trading_side", "LONG"));
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        when(configs.findByUserAndActiveTrue(user)).thenReturn(List.of(config));

        BotConfigController controller = new BotConfigController(configs, users);
        var authentication = new UsernamePasswordAuthenticationToken(
                user.getEmail(), null, List.of(new SimpleGrantedAuthority("ROLE_USER")));

        var response = controller.getActiveConfigs(authentication);

        assertEquals(200, response.getStatusCode().value());
        assertEquals("LONG", response.getBody().get(0).getParameters().getTradingSide());
    }

    @Test
    void userCanDeleteOnlyTheirOwnStrategy() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        BotConfig ownedConfig = new BotConfig();
        ownedConfig.setSymbol("SOLUSDT");
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        when(configs.findByUserAndSymbol(user, "SOLUSDT")).thenReturn(Optional.of(ownedConfig));

        BotConfigController controller = new BotConfigController(configs, users);
        var authentication = new UsernamePasswordAuthenticationToken(
                user.getEmail(), null, List.of(new SimpleGrantedAuthority("ROLE_USER")));

        var response = controller.deleteConfig("SOLUSDT", authentication);

        assertEquals(204, response.getStatusCode().value());
        verify(configs).delete(ownedConfig);
    }

    @Test
    void deletingAnotherUsersStrategyDoesNotDeleteIt() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        when(configs.findByUserAndSymbol(user, "SOLUSDT")).thenReturn(Optional.empty());

        BotConfigController controller = new BotConfigController(configs, users);
        var authentication = new UsernamePasswordAuthenticationToken(
                user.getEmail(), null, List.of(new SimpleGrantedAuthority("ROLE_USER")));

        var response = controller.deleteConfig("SOLUSDT", authentication);

        assertEquals(404, response.getStatusCode().value());
        verify(configs, org.mockito.Mockito.never()).delete(org.mockito.ArgumentMatchers.any(BotConfig.class));
    }

    @Test
    void workerCanPersistCycleProgressForOwnedStrategy() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        EncryptionService encryption = mock(EncryptionService.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        BotConfig config = new BotConfig();
        config.setSymbol("SOLUSDT");
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        when(configs.findByUserAndSymbol(user, "SOLUSDT")).thenReturn(Optional.of(config));
        when(configs.save(config)).thenReturn(config);

        WorkerSessionsController controller = new WorkerSessionsController(users, configs, encryption);
        var authentication = new UsernamePasswordAuthenticationToken(
                "worker-service", null, List.of(new SimpleGrantedAuthority("ROLE_WORKER")));
        var request = new WorkerSessionsController.CycleStateUpdate(
                user.getEmail(), "SOLUSDT", 68.5, 3, 0.0, 0, 68.5, 0.0,
                List.of(70.0, 68.5, 67.5), List.of(),
                List.of(1, 2, 3), List.of(), List.of(3), List.of());

        var response = controller.updateCycleState(request, authentication);

        assertEquals(204, response.getStatusCode().value());
        assertEquals(68.5, config.getLastLongEntryPrice(), 0.00001);
        assertEquals(68.5, config.getLastLongPrice(), 0.00001);
        assertEquals(3, config.getLongTradeCount());
        assertEquals(0.0, config.getLastShortEntryPrice(), 0.00001);
        assertEquals(0, config.getShortTradeCount());
        assertEquals(List.of(1, 2, 3), config.getLongEntrySequences());
        assertEquals(List.of(3), config.getLongTpFilledEntrySequences());
        verify(configs).save(config);
    }

    @Test
    void workerCanClearLastEntryWhenEveryTradeTakeProfitIsFilled() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        EncryptionService encryption = mock(EncryptionService.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        BotConfig config = new BotConfig();
        config.setSymbol("SOLUSDT");
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        when(configs.findByUserAndSymbol(user, "SOLUSDT")).thenReturn(Optional.of(config));
        when(configs.save(config)).thenReturn(config);

        WorkerSessionsController controller = new WorkerSessionsController(users, configs, encryption);
        var authentication = new UsernamePasswordAuthenticationToken(
                "worker-service", null, List.of(new SimpleGrantedAuthority("ROLE_WORKER")));
        var request = new WorkerSessionsController.CycleStateUpdate(
                user.getEmail(), "SOLUSDT", 0.0, 2, 0.0, 0, 68.5, 0.0,
                List.of(70.0, 68.5), List.of(),
                List.of(1, 2), List.of(), List.of(1, 2), List.of());

        var response = controller.updateCycleState(request, authentication);

        assertEquals(204, response.getStatusCode().value());
        assertEquals(0.0, config.getLastLongEntryPrice(), 0.00001);
        assertEquals(List.of(1, 2), config.getLongTpFilledEntrySequences());
        verify(configs).save(config);
    }

    @Test
    void activeStrategyWithoutPersistedCycleStateIsMonitored() {
        BotConfig config = new BotConfig();
        config.setActive(true);

        assertEquals(true, WorkerSessionsController.shouldMonitorStrategy(config));
    }

    @Test
    void pausedStrategyWithPersistedEntriesRemainsMonitored() {
        BotConfig config = new BotConfig();
        config.setActive(false);
        config.setLongTradeCount(2);
        config.setLongEntryPrices(List.of(70.0, 68.5));

        assertEquals(true, WorkerSessionsController.shouldMonitorStrategy(config));
    }

    @Test
    void pausedStrategyWithoutPersistedCycleStateIsNotMonitored() {
        BotConfig config = new BotConfig();
        config.setActive(false);

        assertFalse(WorkerSessionsController.shouldMonitorStrategy(config));
    }

    @Test
    void workerSyncHealthRetainsLastSuccessfulSnapshotOnFailure() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        EncryptionService encryption = mock(EncryptionService.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        BotConfig config = new BotConfig();
        config.setSymbol("SOLUSDT");
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        when(configs.findByUserAndSymbol(user, "SOLUSDT")).thenReturn(Optional.of(config));
        when(configs.save(config)).thenReturn(config);

        WorkerSessionsController controller = new WorkerSessionsController(users, configs, encryption);
        var authentication = new UsernamePasswordAuthenticationToken(
                "worker-service", null, List.of(new SimpleGrantedAuthority("ROLE_WORKER")));
        var activeTakeProfitOrders = List.of(
                new WorkerSessionsController.ActiveTakeProfitOrder("tp-order-1", "LONG", 71.25));
        var activePositionEntries = List.of(
                new WorkerSessionsController.ActivePositionEntry("LONG", 1, 70.5));
        var successfulSync = new WorkerSessionsController.SyncHealthUpdate(
                user.getEmail(), "SOLUSDT", true, 1, 0, true, 2,
                activeTakeProfitOrders, activePositionEntries);

        var successResponse = controller.updateSyncHealth(successfulSync, authentication);
        var lastPositionSync = config.getPositionSyncUpdatedAt();
        var lastOrderSync = config.getOrderSyncUpdatedAt();

        assertEquals(204, successResponse.getStatusCode().value());
        assertEquals(1, config.getLongPositionCount());
        assertEquals(0, config.getShortPositionCount());
        assertEquals(2, config.getPendingOrderCount());
        assertEquals(Map.of(
                "orderId", "tp-order-1",
                "direction", "LONG",
                "price", 71.25), config.getActiveTakeProfitOrders().get(0));
        assertEquals(Map.of(
                "direction", "LONG",
                "entrySequence", 1,
                "price", 70.5), config.getActivePositionEntries().get(0));
        assertNotNull(lastPositionSync);
        assertNotNull(lastOrderSync);

        var failedSync = new WorkerSessionsController.SyncHealthUpdate(
                user.getEmail(), "SOLUSDT", false, null, null, false, null, null, null);
        var failureResponse = controller.updateSyncHealth(failedSync, authentication);

        assertEquals(204, failureResponse.getStatusCode().value());
        assertEquals(false, config.getPositionSyncAvailable());
        assertEquals(false, config.getOrderSyncAvailable());
        assertEquals(lastPositionSync, config.getPositionSyncUpdatedAt());
        assertEquals(lastOrderSync, config.getOrderSyncUpdatedAt());
        assertEquals(1, config.getLongPositionCount());
        assertEquals(2, config.getPendingOrderCount());
        assertEquals(1, config.getActiveTakeProfitOrders().size());

        var invalidOrderSync = new WorkerSessionsController.SyncHealthUpdate(
                user.getEmail(), "SOLUSDT", true, 1, 0, true, 1,
                List.of(new WorkerSessionsController.ActiveTakeProfitOrder(
                        "invalid-order", "LONG", 0.0)), List.of());
        var invalidResponse = controller.updateSyncHealth(invalidOrderSync, authentication);
        assertEquals(400, invalidResponse.getStatusCode().value());

        var invalidEntrySync = new WorkerSessionsController.SyncHealthUpdate(
                user.getEmail(), "SOLUSDT", true, 1, 0, false, null, null,
                List.of(new WorkerSessionsController.ActivePositionEntry("LONG", 0, 70.5)));
        assertEquals(400, controller.updateSyncHealth(invalidEntrySync, authentication)
                .getStatusCode().value());
        verify(configs, org.mockito.Mockito.times(2)).save(config);
    }

    @Test
    void workerCannotPersistCycleProgressWithInvalidSideState() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        EncryptionService encryption = mock(EncryptionService.class);
        WorkerSessionsController controller = new WorkerSessionsController(users, configs, encryption);
        var authentication = new UsernamePasswordAuthenticationToken(
                "worker-service", null, List.of(new SimpleGrantedAuthority("ROLE_WORKER")));
        var request = new WorkerSessionsController.CycleStateUpdate(
                "user@example.com", "SOLUSDT", 0.0, 1, 0.0, 0, 0.0, 0.0,
                List.of(), List.of(), List.of(), List.of(), List.of(), List.of());

        var response = controller.updateCycleState(request, authentication);

        assertEquals(400, response.getStatusCode().value());
        verify(configs, org.mockito.Mockito.never()).save(org.mockito.ArgumentMatchers.any(BotConfig.class));
    }

    @Test
    void workerPersistsPerIndicatorDirectionStatus() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        EncryptionService encryption = mock(EncryptionService.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        BotConfig config = new BotConfig();
        config.setSymbol("SOLUSDT");
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        when(configs.findByUserAndSymbol(user, "SOLUSDT")).thenReturn(Optional.of(config));
        when(configs.save(config)).thenReturn(config);

        WorkerSessionsController controller = new WorkerSessionsController(users, configs, encryption);
        var authentication = new UsernamePasswordAuthenticationToken(
                "worker-service", null, List.of(new SimpleGrantedAuthority("ROLE_WORKER")));
        var request = new WorkerSessionsController.IndicatorStateUpdate(
                user.getEmail(), "SOLUSDT",
                List.of(new WorkerSessionsController.IndicatorStatus("RSI", "RSI 14", "1h",
                        true, true, false)));

        var response = controller.updateIndicatorState(request, authentication);

        assertEquals(204, response.getStatusCode().value());
        assertEquals(true, config.getIndicatorStatuses().get(0).get("long_passed"));
        assertEquals(false, config.getIndicatorStatuses().get(0).get("short_passed"));
        assertNotNull(config.getIndicatorStatusUpdatedAt());
        verify(configs).save(config);
    }

    @Test
    void workerRejectsEntryHistoryThatDoesNotMatchItsLastEntry() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        EncryptionService encryption = mock(EncryptionService.class);
        WorkerSessionsController controller = new WorkerSessionsController(users, configs, encryption);
        var authentication = new UsernamePasswordAuthenticationToken(
                "worker-service", null, List.of(new SimpleGrantedAuthority("ROLE_WORKER")));
        var request = new WorkerSessionsController.CycleStateUpdate(
                "user@example.com", "SOLUSDT", 67.5, 2, 0.0, 0,
                68.5, 0.0, List.of(70.0), List.of(),
                List.of(1), List.of(), List.of(), List.of());

        var response = controller.updateCycleState(request, authentication);

        assertEquals(400, response.getStatusCode().value());
        verify(configs, org.mockito.Mockito.never()).save(org.mockito.ArgumentMatchers.any(BotConfig.class));
    }

    @Test
    void workerRejectsFilledSequenceWithoutMatchingEntry() {
        BotConfigRepository configs = mock(BotConfigRepository.class);
        AppUserRepository users = mock(AppUserRepository.class);
        EncryptionService encryption = mock(EncryptionService.class);
        WorkerSessionsController controller = new WorkerSessionsController(users, configs, encryption);
        var authentication = new UsernamePasswordAuthenticationToken(
                "worker-service", null, List.of(new SimpleGrantedAuthority("ROLE_WORKER")));
        var request = new WorkerSessionsController.CycleStateUpdate(
                "user@example.com", "SOLUSDT", 67.5, 1, 0.0, 0,
                68.5, 0.0, List.of(67.5), List.of(),
                List.of(1), List.of(), List.of(2), List.of());

        var response = controller.updateCycleState(request, authentication);

        assertEquals(400, response.getStatusCode().value());
        verify(configs, org.mockito.Mockito.never()).save(org.mockito.ArgumentMatchers.any(BotConfig.class));
    }
}
