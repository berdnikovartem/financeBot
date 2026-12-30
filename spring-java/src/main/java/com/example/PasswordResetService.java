package com.example;

import org.slf4j.Logger;
import org.slf4j.LoggerFactory;
import org.springframework.beans.factory.annotation.Value;
import org.springframework.mail.MailException;
import org.springframework.mail.SimpleMailMessage;
import org.springframework.mail.javamail.JavaMailSender;
import org.springframework.security.crypto.password.PasswordEncoder;
import org.springframework.stereotype.Service;
import org.springframework.transaction.annotation.Transactional;

import javax.crypto.Mac;
import javax.crypto.spec.SecretKeySpec;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.time.Instant;
import java.time.temporal.ChronoUnit;
import java.util.HexFormat;
import java.util.Locale;

@Service
public class PasswordResetService {
    static final int CODE_LENGTH = 8;
    static final int MAX_ATTEMPTS = 5;
    static final long RESEND_DELAY_SECONDS = 60;
    private static final Logger logger = LoggerFactory.getLogger(PasswordResetService.class);
    private static final SecureRandom random = new SecureRandom();

    private final AppUserRepository users;
    private final PasswordResetChallengeRepository challenges;
    private final JavaMailSender mailSender;
    private final PasswordEncoder passwordEncoder;
    private final RefreshTokenService refreshTokens;
    private final String signingSecret;
    private final String fromAddress;

    public PasswordResetService(AppUserRepository users,
                                PasswordResetChallengeRepository challenges,
                                JavaMailSender mailSender,
                                PasswordEncoder passwordEncoder,
                                RefreshTokenService refreshTokens,
                                @Value("${app.jwt.secret}") String signingSecret,
                                @Value("${app.mail.from}") String fromAddress) {
        this.users = users;
        this.challenges = challenges;
        this.mailSender = mailSender;
        this.passwordEncoder = passwordEncoder;
        this.refreshTokens = refreshTokens;
        this.signingSecret = signingSecret;
        this.fromAddress = fromAddress;
    }

    @Transactional
    public void requestCode(String email) {
        String normalizedEmail = normalizeEmail(email);
        AppUser user = users.findByEmailForUpdate(normalizedEmail).orElse(null);
        if (user == null) return;
        if (fromAddress.isBlank()) {
            logger.error("Password reset email is not configured; set MAIL_FROM or MAIL_USERNAME.");
            return;
        }

        Instant now = Instant.now();
        PasswordResetChallenge challenge = challenges.findForUser(user.getId()).orElse(null);
        if (challenge != null && challenge.getCreatedAt()
                .plusSeconds(RESEND_DELAY_SECONDS).isAfter(now)) {
            return;
        }

        String code = String.format(Locale.ROOT, "%08d", random.nextInt(100_000_000));
        if (challenge == null) {
            challenge = new PasswordResetChallenge(user, codeHash(normalizedEmail, code),
                    now, now.plus(10, ChronoUnit.MINUTES));
        } else {
            challenge.replaceCode(codeHash(normalizedEmail, code),
                    now, now.plus(10, ChronoUnit.MINUTES));
        }
        challenges.save(challenge);

        SimpleMailMessage message = new SimpleMailMessage();
        message.setFrom(fromAddress);
        message.setTo(user.getEmail());
        message.setSubject("Your password reset code");
        message.setText("Your password reset code is " + code +
                ". It expires in 10 minutes. If you did not request this, you can ignore this email.");
        try {
            mailSender.send(message);
        } catch (MailException exception) {
            logger.error("Could not send password reset email for user id {}", user.getId(), exception);
        }
    }

    @Transactional
    public boolean completeReset(String email, String code, String newPassword) {
        String normalizedEmail = normalizeEmail(email);
        if (code == null || !code.matches("\\d{" + CODE_LENGTH + "}")) return false;
        if (newPassword == null || newPassword.length() < 12) return false;

        AppUser user = users.findByEmailForUpdate(normalizedEmail).orElse(null);
        if (user == null) return false;
        PasswordResetChallenge challenge = challenges.findForUser(user.getId()).orElse(null);
        if (challenge == null) return false;

        Instant now = Instant.now();
        if (!challenge.getExpiresAt().isAfter(now)) {
            challenges.delete(challenge);
            return false;
        }
        if (challenge.getFailedAttempts() >= MAX_ATTEMPTS) return false;

        byte[] expected = HexFormat.of().parseHex(challenge.getCodeHash());
        byte[] supplied = HexFormat.of().parseHex(codeHash(normalizedEmail, code));
        if (!MessageDigest.isEqual(expected, supplied)) {
            challenge.recordFailedAttempt();
            return false;
        }

        user.setPasswordHash(passwordEncoder.encode(newPassword));
        users.save(user);
        challenges.delete(challenge);
        refreshTokens.revokeAll(user);
        return true;
    }

    private String codeHash(String email, String code) {
        try {
            Mac mac = Mac.getInstance("HmacSHA256");
            mac.init(new SecretKeySpec(signingSecret.getBytes(StandardCharsets.UTF_8), "HmacSHA256"));
            byte[] digest = mac.doFinal((email + "\n" + code).getBytes(StandardCharsets.UTF_8));
            return HexFormat.of().formatHex(digest);
        } catch (GeneralSecurityException exception) {
            throw new IllegalStateException("Could not protect password reset code", exception);
        }
    }

    private String normalizeEmail(String email) {
        return email == null ? "" : email.trim().toLowerCase(Locale.ROOT);
    }
}
