-- release: 0.0.1-alpha
-- player.db schema v4: per-character hunger.
-- Hunger is live character state (0..combat.hunger_max, full by default). The low-hunger regen penalty
-- arrives with the combat slice; for now this just stores the value so the HUD vital bar can show it.
-- ALTER (not a fresh table) so existing characters keep their data and pick up a full bar.
ALTER TABLE characters ADD COLUMN hunger INTEGER NOT NULL DEFAULT 100;
