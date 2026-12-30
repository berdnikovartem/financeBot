ALTER TABLE app_users
    ADD COLUMN pionex_api_key_encrypted VARCHAR(4096),
    ADD COLUMN pionex_api_secret_encrypted VARCHAR(4096);

ALTER TABLE bot_configs
    ADD COLUMN exchange VARCHAR(32) NOT NULL DEFAULT 'BITUNIX';

ALTER TABLE bot_configs
    ADD CONSTRAINT bot_configs_exchange_check CHECK (exchange IN ('BITUNIX', 'PIONEX'));
