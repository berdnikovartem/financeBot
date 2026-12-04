ALTER TABLE bot_configs
    ADD COLUMN IF NOT EXISTS active_take_profit_orders JSONB NOT NULL DEFAULT '[]'::jsonb;
