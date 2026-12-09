-- release: 0.4.5-alpha
-- content sha256: 56ff15632eb957924c4a953eb772f585c092d2143e89610c2b521e27822f52ad
-- dev-62-wings: the three trial wing items of 0231 leave the world content: items 310 `nightbrand_wings`, 311 `ossuary_wings`
--   and 312 `seraph_wings`, with their enUS name and description rows. The art did not reach the wanted quality.
-- No world row references them (0231 linked no drop, shop, recipe or effect row). Players' copies must be gone first:
--   player_items.item_id (X1) is a NO ACTION key, and the world schema is ensured before player in every boot, so the player
--   copies are removed by a player migration in an EARLIER boot (the order of player 0004 / world 0089, HB-0592).
--   gamedata's ground_items and buyback_history go by their cascade.
-- Matched by id AND item_name so a reused id can never delete other content. Re-running converges (deletes only).

DELETE FROM `localization` WHERE `key` IN ('item.nightbrand_wings.name', 'item.nightbrand_wings.description', 'item.ossuary_wings.name', 'item.ossuary_wings.description', 'item.seraph_wings.name', 'item.seraph_wings.description');

DELETE FROM `items` WHERE (`id` = 310 AND `item_name` = 'nightbrand_wings') OR (`id` = 311 AND `item_name` = 'ossuary_wings') OR (`id` = 312 AND `item_name` = 'seraph_wings');
