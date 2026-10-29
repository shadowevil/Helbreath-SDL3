-- release: 0.4.5-alpha
-- HB-0770 (combat stats): chain_hose (world item 103) moves from the body slot to pants (world 0158), so a copy worn today
--   would sit in a slot it no longer fits. Every worn copy (location 1, equipped) goes to the inventory (location 0) with
--   worn_slot 0; pos_x / pos_y are kept (the bag is free placement). The id is stated, as player 0006 does.
-- Re-running converges: no worn copy is left to move.

UPDATE `player_items` SET `location` = 0, `worn_slot` = 0 WHERE `item_id` = 103 AND `location` = 1;
