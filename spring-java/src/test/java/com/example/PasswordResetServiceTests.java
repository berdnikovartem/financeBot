package com.example;

import org.junit.jupiter.api.Test;
import org.springframework.mail.SimpleMailMessage;
import org.springframework.mail.javamail.JavaMailSender;
import org.springframework.security.crypto.password.PasswordEncoder;

import java.util.Optional;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertNotEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;
import static org.mockito.ArgumentMatchers.any;
import static org.mockito.ArgumentMatchers.isNull;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.never;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.when;

class PasswordResetServiceTests {
    private static final String EMAIL = "user@example.com";
    private static final String NEW_PASSWORD = "a-secure-new-password";
    private static final String SIGNING_SECRET = "a-signing-secret-that-is-long-enough";

    @Test
    void sendsOneTimeCodeAndResetsPasswordAndRefreshSessions() {
        AppUserRepository users = mock(AppUserRepository.class);
        PasswordResetChallengeRepository challenges = mock(PasswordResetChallengeRepository.class);
        JavaMailSender mailSender = mock(JavaMailSender.class);
        PasswordEncoder passwordEncoder = mock(PasswordEncoder.class);
        RefreshTokenService refreshTokens = mock(RefreshTokenService.class);
        AppUser user = new AppUser(EMAIL, "old-password-hash");
        when(users.findByEmailForUpdate(EMAIL)).thenReturn(Optional.of(user));
        when(challenges.findForUser(isNull())).thenReturn(Optional.empty());
        when(challenges.save(any(PasswordResetChallenge.class)))
                .thenAnswer(invocation -> invocation.getArgument(0));
        when(passwordEncoder.encode(NEW_PASSWORD)).thenReturn("new-password-hash");
        PasswordResetService service = service(users, challenges, mailSender, passwordEncoder, refreshTokens);

        service.requestCode("  USER@example.com ");

        var mail = org.mockito.ArgumentCaptor.forClass(SimpleMailMessage.class);
        verify(mailSender).send(mail.capture());
        assertEquals(EMAIL, mail.getValue().getTo()[0]);
        Matcher codeMatch = Pattern.compile("\\b(\\d{8})\\b")
                .matcher(mail.getValue().getText());
        assertTrue(codeMatch.find());
        String code = codeMatch.group(1);

        var challengeCaptor = org.mockito.ArgumentCaptor.forClass(PasswordResetChallenge.class);
        verify(challenges).save(challengeCaptor.capture());
        PasswordResetChallenge challenge = challengeCaptor.getValue();
        assertNotEquals(code, challenge.getCodeHash());
        when(challenges.findForUser(isNull())).thenReturn(Optional.of(challenge));

        assertTrue(service.completeReset(EMAIL, code, NEW_PASSWORD));

        assertEquals("new-password-hash", user.getPasswordHash());
        verify(users).save(user);
        verify(challenges).delete(challenge);
        verify(refreshTokens).revokeAll(user);
    }

    @Test
    void hidesUnknownAccountsAndEnforcesPerAccountResendDelay() {
        AppUserRepository users = mock(AppUserRepository.class);
        PasswordResetChallengeRepository challenges = mock(PasswordResetChallengeRepository.class);
        JavaMailSender mailSender = mock(JavaMailSender.class);
        AppUser user = new AppUser(EMAIL, "password-hash");
        PasswordResetChallenge challenge = new PasswordResetChallenge(
                user, "stored-hash", java.time.Instant.now(), java.time.Instant.now().plusSeconds(600));
        when(users.findByEmailForUpdate("missing@example.com")).thenReturn(Optional.empty());
        when(users.findByEmailForUpdate(EMAIL)).thenReturn(Optional.of(user));
        when(challenges.findForUser(isNull())).thenReturn(Optional.of(challenge));
        PasswordResetService service = service(
                users, challenges, mailSender, mock(PasswordEncoder.class), mock(RefreshTokenService.class));

        service.requestCode("missing@example.com");
        service.requestCode(EMAIL);

        verify(mailSender, never()).send(any(SimpleMailMessage.class));
        verify(challenges, never()).save(any(PasswordResetChallenge.class));
    }

    @Test
    void doesNotCreateAChallengeWithoutASenderAddress() {
        AppUserRepository users = mock(AppUserRepository.class);
        PasswordResetChallengeRepository challenges = mock(PasswordResetChallengeRepository.class);
        JavaMailSender mailSender = mock(JavaMailSender.class);
        AppUser user = new AppUser(EMAIL, "password-hash");
        when(users.findByEmailForUpdate(EMAIL)).thenReturn(Optional.of(user));
        PasswordResetService service = new PasswordResetService(
                users, challenges, mailSender, mock(PasswordEncoder.class),
                mock(RefreshTokenService.class), SIGNING_SECRET, "");

        service.requestCode(EMAIL);

        verify(challenges, never()).findForUser(isNull());
        verify(challenges, never()).save(any(PasswordResetChallenge.class));
        verify(mailSender, never()).send(any(SimpleMailMessage.class));
    }

    @Test
    void limitsInvalidCodeAttemptsAndRejectsTheCodeAfterTheLimit() {
        AppUserRepository users = mock(AppUserRepository.class);
        PasswordResetChallengeRepository challenges = mock(PasswordResetChallengeRepository.class);
        JavaMailSender mailSender = mock(JavaMailSender.class);
        PasswordEncoder passwordEncoder = mock(PasswordEncoder.class);
        AppUser user = new AppUser(EMAIL, "password-hash");
        PasswordResetChallenge challenge = new PasswordResetChallenge(
                user, "0".repeat(64), java.time.Instant.now(), java.time.Instant.now().plusSeconds(600));
        when(users.findByEmailForUpdate(EMAIL)).thenReturn(Optional.of(user));
        when(challenges.findForUser(isNull())).thenReturn(Optional.of(challenge));
        PasswordResetService service = service(
                users, challenges, mailSender, passwordEncoder, mock(RefreshTokenService.class));

        for (int attempt = 0; attempt < PasswordResetService.MAX_ATTEMPTS; attempt++) {
            assertFalse(service.completeReset(EMAIL, "00000000", NEW_PASSWORD));
        }

        assertEquals(PasswordResetService.MAX_ATTEMPTS, challenge.getFailedAttempts());
        assertFalse(service.completeReset(EMAIL, "00000001", NEW_PASSWORD));
        verify(passwordEncoder, never()).encode(any(String.class));
    }

    private PasswordResetService service(AppUserRepository users,
                                         PasswordResetChallengeRepository challenges,
                                         JavaMailSender mailSender,
                                         PasswordEncoder passwordEncoder,
                                         RefreshTokenService refreshTokens) {
        return new PasswordResetService(users, challenges, mailSender, passwordEncoder,
                refreshTokens, SIGNING_SECRET, "no-reply@example.com");
    }
}
