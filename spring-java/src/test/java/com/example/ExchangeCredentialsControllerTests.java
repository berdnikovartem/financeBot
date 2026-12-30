package com.example;

import org.junit.jupiter.api.Test;
import org.springframework.security.authentication.UsernamePasswordAuthenticationToken;
import org.springframework.security.core.authority.SimpleGrantedAuthority;

import java.util.List;
import java.util.Optional;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.never;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.when;

class ExchangeCredentialsControllerTests {
    @Test
    void storesEncryptedPionexCredentialsForAuthenticatedUser() {
        AppUserRepository users = mock(AppUserRepository.class);
        EncryptionService encryption = mock(EncryptionService.class);
        AppUser user = new AppUser("user@example.com", "password-hash");
        when(users.findByEmail(user.getEmail())).thenReturn(Optional.of(user));
        when(encryption.encrypt("pionex-key")).thenReturn("encrypted-key");
        when(encryption.encrypt("pionex-secret")).thenReturn("encrypted-secret");
        var authentication = new UsernamePasswordAuthenticationToken(
                user.getEmail(), null, List.of(new SimpleGrantedAuthority("ROLE_USER")));
        ExchangeCredentialsController controller = new ExchangeCredentialsController(users, encryption);

        var response = controller.update("pionex",
                new ExchangeCredentialsRequest("pionex-key", "pionex-secret"), authentication);

        assertEquals(204, response.getStatusCode().value());
        assertEquals("encrypted-key", user.getPionexApiKeyEncrypted());
        assertEquals("encrypted-secret", user.getPionexApiSecretEncrypted());
        verify(users).save(user);
    }

    @Test
    void rejectsUnsupportedExchangeWithoutPersistingCredentials() {
        AppUserRepository users = mock(AppUserRepository.class);
        EncryptionService encryption = mock(EncryptionService.class);
        var authentication = new UsernamePasswordAuthenticationToken(
                "user@example.com", null, List.of(new SimpleGrantedAuthority("ROLE_USER")));
        ExchangeCredentialsController controller = new ExchangeCredentialsController(users, encryption);

        var response = controller.update("unknown",
                new ExchangeCredentialsRequest("key", "secret"), authentication);

        assertEquals(400, response.getStatusCode().value());
        verify(users, never()).save(org.mockito.ArgumentMatchers.any(AppUser.class));
    }
}
