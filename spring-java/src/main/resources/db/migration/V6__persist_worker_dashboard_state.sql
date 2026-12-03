ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS long_entry_prices JSONB NOT NULL DEFAULT '[]'::jsonb;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS short_entry_prices JSONB NOT NULL DEFAULT '[]'::jsonb;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS indicator_statuses JSONB NOT NULL DEFAULT '[]'::jsonb;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS indicator_status_updated_at TIMESTAMP WITH TIME ZONE;
