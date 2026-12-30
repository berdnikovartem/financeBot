package com.example;

import org.springframework.http.ResponseEntity;
import org.springframework.security.core.Authentication;
import org.springframework.web.bind.annotation.GetMapping;
import org.springframework.web.bind.annotation.RequestMapping;
import org.springframework.web.bind.annotation.RestController;

@RestController
@RequestMapping("/api/v1/worker")
public class WorkerSessionController {
    private final AppUserRepository users;
    private final EncryptionService encryption;

    public WorkerSessionController(AppUserRepository users, EncryptionService encryption) {
        this.users = users;
        this.encryption = encryption;
    }

    @GetMapping("/session")
    public ResponseEntity<WorkerSessionResponse> session(Authentication authentication) {
        AppUser user = users.findByEmail(authentication.getName()).orElseThrow();
        boolean hasBitunixCredentials = user.getBitunixApiKeyEncrypted() != null &&
                user.getBitunixApiSecretEncrypted() != null;
        boolean hasPionexCredentials = user.getPionexApiKeyEncrypted() != null &&
                user.getPionexApiSecretEncrypted() != null;
        if (!hasBitunixCredentials && !hasPionexCredentials) {
            return ResponseEntity.notFound().build();
        }
        return ResponseEntity.ok(new WorkerSessionResponse(
                user.getEmail(),
                hasBitunixCredentials ? encryption.decrypt(user.getBitunixApiKeyEncrypted()) : "",
                hasBitunixCredentials ? encryption.decrypt(user.getBitunixApiSecretEncrypted()) : "",
                hasPionexCredentials ? encryption.decrypt(user.getPionexApiKeyEncrypted()) : "",
                hasPionexCredentials ? encryption.decrypt(user.getPionexApiSecretEncrypted()) : "",
                java.util.List.of()));
    }
}