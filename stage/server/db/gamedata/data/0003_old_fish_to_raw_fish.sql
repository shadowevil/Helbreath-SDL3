-- release: 0.4.0-alpha
-- HB-0674: the plain fish items 11 `walleye` and 12 `red_carp` are retired in favour of 136 `raw_walleye` and 139
-- `raw_red_carp` (world 0123 prepares it, world 0124 deletes 11 and 12 in a LATER boot). ground_items and
-- buyback_history point at world items with ON DELETE CASCADE, so the delete alone would silently drop the dropped
-- and the bought-back fish; they are moved to the raw items instead. Ids are stated, not read from the world
-- schema, whose name differs per channel and verify run. Re-running converges: no row of item 11 or 12 is left.

UPDATE `ground_items` SET `item_id` = 136 WHERE `item_id` = 11;
UPDATE `ground_items` SET `item_id` = 139 WHERE `item_id` = 12;
UPDATE `buyback_history` SET `item_id` = 136 WHERE `item_id` = 11;
UPDATE `buyback_history` SET `item_id` = 139 WHERE `item_id` = 12;
