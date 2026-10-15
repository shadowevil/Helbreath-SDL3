-- release: 0.3.1-alpha
-- HB-0592: the temporary Frostmourne (world item 115, world 0087) leaves the world content. X1 (player_items ->
-- world items) is NO ACTION, so the players' copies go first, here. World's delete of the item is a later world
-- migration (0089): the world schema is ensured before this one in every boot, so it cannot run in the same boot
-- that clears these rows. The id is stated rather than read from the world schema, whose name differs per
-- channel and verify run. Re-running converges (delete only).

DELETE FROM `player_items` WHERE `item_id` = 115;
