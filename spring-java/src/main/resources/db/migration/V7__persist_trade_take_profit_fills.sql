ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS long_entry_sequences JSONB NOT NULL DEFAULT '[]'::jsonb;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS short_entry_sequences JSONB NOT NULL DEFAULT '[]'::jsonb;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS long_tp_filled_entry_sequences JSONB NOT NULL DEFAULT '[]'::jsonb;

ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS short_tp_filled_entry_sequences JSONB NOT NULL DEFAULT '[]'::jsonb;
