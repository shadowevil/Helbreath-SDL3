-- release: 0.4.5-alpha
-- dev-62-wings: the three trial wing items (world items 310 `nightbrand_wings`, 311 `ossuary_wings`, 312 `seraph_wings`,
--   world 0231) leave the world content. X1 (player_items -> world items) is NO ACTION, so the players' copies go first,
--   here. World's delete of the items is world 0232, a later boot: the world schema is ensured before this one in every
--   boot, so it cannot run in the same boot that clears these rows. The ids are stated rather than read from the world
--   schema, whose name differs per channel and verify run. Re-running converges (delete only).

DELETE FROM `player_items` WHERE `item_id` IN (310, 311, 312);
