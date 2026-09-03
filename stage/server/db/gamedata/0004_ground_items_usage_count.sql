-- release: 0.0.1-alpha
-- gamedata.db schema v4: per-instance usage charges on ground items (the item use-effect system).
-- The dropped-item counterpart of player_items.usage_count (0009): a partly-drunk potion dropped on
-- the ground keeps the charges it had spent, so picking it back up preserves them. 0 = a fresh, unused
-- unit; irrelevant for items with no effect. ALTER so any items resumed from an older gamedata.db pick
-- up 0. Added alongside the matching player.db player_items column in the same effects slice.
ALTER TABLE ground_items ADD COLUMN usage_count INTEGER NOT NULL DEFAULT 0;
