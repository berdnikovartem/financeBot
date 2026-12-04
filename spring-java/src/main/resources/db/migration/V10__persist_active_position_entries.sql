ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS active_position_entries JSONB NOT NULL DEFAULT '[]'::jsonb;
