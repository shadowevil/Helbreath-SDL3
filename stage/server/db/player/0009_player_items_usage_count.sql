-- release: 0.0.1-alpha
-- player.db schema v9: per-instance usage charges on owned items (the item use-effect system).
-- usage_count is how many activations the ACTIVE unit of this instance has already spent. When it
-- reaches the item's max_usage (world.db items.max_usage) one unit is consumed - the stack quantity
-- drops by one and usage_count resets for the next unit, or the row is deleted when the last unit
-- goes. 0 = a fresh, unused unit; irrelevant for items with no effect (max_usage 0). ALTER (not a
-- fresh table) so existing owned items keep their data and pick up 0. Added alongside the matching
-- gamedata.db ground_items column in the same effects slice (0004_ground_items_usage_count.sql).
ALTER TABLE player_items ADD COLUMN usage_count INTEGER NOT NULL DEFAULT 0;
