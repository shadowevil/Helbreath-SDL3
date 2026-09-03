-- release: 0.0.1-alpha
-- player.db schema v11: per-instance item durability (docs/plans/shop-dialog.md, phase 2a). Wear is
-- decremented by combat, restored by a shop repair; 0 on a wearable item = BROKEN (auto-unequipped,
-- cannot be equipped or used until repaired). -1 = "not yet initialized": the server heals it to the
-- definition's max_durability when the inventory is loaded, so items owned before this column existed
-- enter play at full durability. Items whose definition is indestructible (max_durability 0) keep 0.
ALTER TABLE player_items ADD COLUMN current_durability INTEGER NOT NULL DEFAULT -1;
