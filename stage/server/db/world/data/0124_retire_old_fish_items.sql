-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it)
-- HB-0674: items 11 `walleye` and 12 `red_carp` leave the world content, with their name rows. Part 2 of 0123: the
-- players' and the ground's copies were repointed to 136 / 139 by player 0006 and gamedata 0003 in an EARLIER boot
-- (player_items.item_id and placed_gameobjects.source_item_id are NO ACTION keys, and the world schema is ensured
-- before player in every boot, so the two cannot share a boot - the order of player 0004 / world 0089, HB-0592).
-- No world row references 11 or 12 (checked in 0123). Matched by id AND item_name so a reused id can never delete
-- other content. Re-running converges (deletes only).

DELETE FROM `localization` WHERE `key` = 'item.walleye.name';
DELETE FROM `localization` WHERE `key` = 'item.red_carp.name';

DELETE FROM `items` WHERE `id` = 11 AND `item_name` = 'walleye';
DELETE FROM `items` WHERE `id` = 12 AND `item_name` = 'red_carp';
