-- release: 0.0.1-alpha
-- gamedata.db schema v7: carry per-instance durability through the ground (docs/plans/shop-dialog.md,
-- phase 2a). A dropped item keeps its wear and comes back with it on pickup - without this, dropping a
-- broken item and picking it up again would mint it back at full durability (a free repair). -1 = "not
-- initialized" (an item dropped before this column existed): the pickup grants it at full durability,
-- matching the player_items migration rule.
ALTER TABLE ground_items ADD COLUMN current_durability INTEGER NOT NULL DEFAULT -1;
