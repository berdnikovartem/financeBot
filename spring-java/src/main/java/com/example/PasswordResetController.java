package com.example;

import org.springframework.http.ResponseEntity;
import org.springframework.web.bind.annotation.PostMapping;
import org.springframework.web.bind.annotation.RequestBody;
import org.springframework.web.bind.annotation.RequestMapping;
import org.springframework.web.bind.annotation.RestController;

import java.util.Map;

@RestController
@RequestMapping("/api/v1/auth/browser/password-reset")
public class PasswordResetController {
    // Keep this response identical for known and unknown emails to prevent account enumeration.
    private static final String REQUEST_MESSAGE =
            "If an account exists for that email, a reset code will be sent shortly.";

    private final PasswordResetService passwordResets;

    public PasswordResetController(PasswordResetService passwordResets) {
        this.passwordResets = passwordResets;
    }

    @PostMapping("/request")
    public ResponseEntity<Map<String, String>> request(@RequestBody PasswordResetStartRequest request) {
        passwordResets.requestCode(request.email());
        return ResponseEntity.accepted().body(Map.of("message", REQUEST_MESSAGE));
    }

    @PostMapping("/confirm")
    public ResponseEntity<?> confirm(@RequestBody PasswordResetCompleteRequest request) {
        if (request.newPassword() == null || request.newPassword().length() < 12) {
            return ResponseEntity.badRequest().body("The new password must be at least 12 characters.");
        }
        if (!passwordResets.completeReset(request.email(), request.code(), request.newPassword())) {
            return ResponseEntity.badRequest().body("The reset code is invalid or expired.");
        }
        return ResponseEntity.ok(Map.of("message", "Password updated. Sign in with your new password."));
    }

    public record PasswordResetStartRequest(String email) {
    }

    public record PasswordResetCompleteRequest(String email, String code, String newPassword) {
    }
}
