-- release: 0.4.0-alpha
-- HB-0674: the plain fish items 11 `walleye` and 12 `red_carp` are retired in favour of 136 `raw_walleye` and 139
-- `raw_red_carp` (world 0123 prepares it, world 0124 deletes 11 and 12 in a LATER boot: player_items.item_id and
-- placed_gameobjects.source_item_id are NO ACTION keys to world items, and the world schema is ensured before this
-- one in every boot - the order player 0004 / world 0089 used for Frostmourne, HB-0592). Ids are stated, not read
-- from the world schema, whose name differs per channel and verify run.
-- Each held stack is moved to the raw item. A raw stack caps at 25 (the raw items' max_stack in world 0117; the old
-- items stacked to 100): where the same character already holds the raw item in the same place (inventory or
-- storage, same colour, unused) and the two quantities fit in 25 together, the old stack folds into the raw one
-- and its row is deleted; every other row (equipped, mailed, or too big to fold) only changes item_id, so no
-- quantity is ever lost. Re-running converges: no row of item 11 or 12 is left to move.

-- 11 walleye -> 136 raw_walleye
CREATE TEMPORARY TABLE `hb0674_fold` AS
SELECT `keep`.`guid` AS `keep_guid`, `src`.`character_id` AS `character_id`, `src`.`location` AS `location`,
	`src`.`color_id` AS `color_id`, `src`.`qty` AS `qty`
FROM (SELECT MIN(`guid`) AS `guid`, `character_id`, `location`, `color_id` FROM `player_items`
		WHERE `item_id` = 136 AND `usage_count` = 0 AND `location` IN (0, 2) GROUP BY `character_id`, `location`, `color_id`) AS `pick`
	JOIN `player_items` AS `keep` ON `keep`.`guid` = `pick`.`guid`
	JOIN (SELECT `character_id`, `location`, `color_id`, SUM(`quantity`) AS `qty` FROM `player_items`
		WHERE `item_id` = 11 AND `usage_count` = 0 AND `location` IN (0, 2) GROUP BY `character_id`, `location`, `color_id`) AS `src`
		ON `src`.`character_id` = `pick`.`character_id` AND `src`.`location` = `pick`.`location` AND `src`.`color_id` = `pick`.`color_id`
WHERE `keep`.`quantity` + `src`.`qty` <= 25;

UPDATE `player_items` AS `k` JOIN `hb0674_fold` AS `f` ON `f`.`keep_guid` = `k`.`guid` SET `k`.`quantity` = `k`.`quantity` + `f`.`qty`;

DELETE `s` FROM `player_items` AS `s` JOIN `hb0674_fold` AS `f`
	ON `s`.`character_id` = `f`.`character_id` AND `s`.`location` = `f`.`location` AND `s`.`color_id` = `f`.`color_id`
WHERE `s`.`item_id` = 11 AND `s`.`usage_count` = 0;

DROP TEMPORARY TABLE `hb0674_fold`;

UPDATE `player_items` SET `item_id` = 136 WHERE `item_id` = 11;
UPDATE `placed_gameobjects` SET `source_item_id` = 136 WHERE `source_item_id` = 11;

-- 12 red_carp -> 139 raw_red_carp
CREATE TEMPORARY TABLE `hb0674_fold` AS
SELECT `keep`.`guid` AS `keep_guid`, `src`.`character_id` AS `character_id`, `src`.`location` AS `location`,
	`src`.`color_id` AS `color_id`, `src`.`qty` AS `qty`
FROM (SELECT MIN(`guid`) AS `guid`, `character_id`, `location`, `color_id` FROM `player_items`
		WHERE `item_id` = 139 AND `usage_count` = 0 AND `location` IN (0, 2) GROUP BY `character_id`, `location`, `color_id`) AS `pick`
	JOIN `player_items` AS `keep` ON `keep`.`guid` = `pick`.`guid`
	JOIN (SELECT `character_id`, `location`, `color_id`, SUM(`quantity`) AS `qty` FROM `player_items`
		WHERE `item_id` = 12 AND `usage_count` = 0 AND `location` IN (0, 2) GROUP BY `character_id`, `location`, `color_id`) AS `src`
		ON `src`.`character_id` = `pick`.`character_id` AND `src`.`location` = `pick`.`location` AND `src`.`color_id` = `pick`.`color_id`
WHERE `keep`.`quantity` + `src`.`qty` <= 25;

UPDATE `player_items` AS `k` JOIN `hb0674_fold` AS `f` ON `f`.`keep_guid` = `k`.`guid` SET `k`.`quantity` = `k`.`quantity` + `f`.`qty`;

DELETE `s` FROM `player_items` AS `s` JOIN `hb0674_fold` AS `f`
	ON `s`.`character_id` = `f`.`character_id` AND `s`.`location` = `f`.`location` AND `s`.`color_id` = `f`.`color_id`
WHERE `s`.`item_id` = 12 AND `s`.`usage_count` = 0;

DROP TEMPORARY TABLE `hb0674_fold`;

UPDATE `player_items` SET `item_id` = 139 WHERE `item_id` = 12;
UPDATE `placed_gameobjects` SET `source_item_id` = 139 WHERE `source_item_id` = 12;
