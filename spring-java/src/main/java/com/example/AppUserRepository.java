package com.example;

import org.springframework.data.jpa.repository.JpaRepository;
import org.springframework.data.jpa.repository.Query;
import org.springframework.data.jpa.repository.Lock;
import org.springframework.data.repository.query.Param;
import jakarta.persistence.LockModeType;

import java.util.List;
import java.util.Optional;

public interface AppUserRepository extends JpaRepository<AppUser, Long> {
    Optional<AppUser> findByEmail(String email);
    @Lock(LockModeType.PESSIMISTIC_WRITE)
    @Query("select u from AppUser u where u.email = :email")
    Optional<AppUser> findByEmailForUpdate(@Param("email") String email);
    boolean existsByEmail(String email);
    List<AppUser> findByBitunixApiKeyEncryptedIsNotNullAndBitunixApiSecretEncryptedIsNotNull();

    @Query("""
            select u from AppUser u
            where (u.bitunixApiKeyEncrypted is not null and u.bitunixApiSecretEncrypted is not null)
               or (u.pionexApiKeyEncrypted is not null and u.pionexApiSecretEncrypted is not null)
            """)
    List<AppUser> findWithExchangeCredentials();
}