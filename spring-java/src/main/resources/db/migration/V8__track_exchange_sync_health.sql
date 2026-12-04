ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS position_sync_available BOOLEAN;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS position_sync_updated_at TIMESTAMPTZ;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS long_position_count INTEGER;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS short_position_count INTEGER;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS order_sync_available BOOLEAN;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS order_sync_updated_at TIMESTAMPTZ;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS pending_order_count INTEGER;
