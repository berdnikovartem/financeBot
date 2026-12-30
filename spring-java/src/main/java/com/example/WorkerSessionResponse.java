package com.example;

public record WorkerSessionResponse(String email,
                                    String bitunixApiKey, String bitunixApiSecret,
                                    String pionexApiKey, String pionexApiSecret,
                                    java.util.List<BotConfigResponse> configs) {
}