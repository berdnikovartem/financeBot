package com.example;

import jakarta.persistence.*;
import java.time.Instant;

@Entity
@Table(name = "password_reset_challenges")
public class PasswordResetChallenge {
    @Id
    @GeneratedValue(strategy = GenerationType.IDENTITY)
    private Long id;

    @OneToOne(fetch = FetchType.LAZY, optional = false)
    @JoinColumn(name = "user_id", nullable = false, unique = true)
    private AppUser user;

    @Column(name = "code_hash", nullable = false, length = 64)
    private String codeHash;

    @Column(name = "created_at", nullable = false)
    private Instant createdAt;

    @Column(name = "expires_at", nullable = false)
    private Instant expiresAt;

    @Column(name = "failed_attempts", nullable = false)
    private int failedAttempts;

    protected PasswordResetChallenge() {
    }

    public PasswordResetChallenge(AppUser user, String codeHash, Instant createdAt, Instant expiresAt) {
        this.user = user;
        replaceCode(codeHash, createdAt, expiresAt);
    }

    public AppUser getUser() { return user; }
    public String getCodeHash() { return codeHash; }
    public Instant getCreatedAt() { return createdAt; }
    public Instant getExpiresAt() { return expiresAt; }
    public int getFailedAttempts() { return failedAttempts; }

    public void replaceCode(String value, Instant created, Instant expires) {
        codeHash = value;
        createdAt = created;
        expiresAt = expires;
        failedAttempts = 0;
    }

    public void recordFailedAttempt() {
        failedAttempts++;
    }
}
