-- release: 0.4.5-alpha
-- HB-0802 (user, 2026-10-30: "author it all once the footprint work lands"): the objects the user placed client-side with the dev
--   Object Editor become world data. Two parts.
-- 1) Five ground pads, gameobjects 1079-1083 -> display ids 1297-1301 (the next free ids after 0173's 1063-1078). Category 3
--   (prop), colour unset, not see-through, and NO gameobject_footprints rows: a pad is walkable ground art drawn on the ground
--   layer (HB-0803), so it blocks nothing. All five exist so 1298 and 1299, unplaced today, can be placed later.
-- 2) Seventeen placements: eleven on travelerzone (Crossroads), one on afarm, five on aresdencity. Statues (display 1281-1296)
--   use the 0173 types 1063-1078 (id = 1063 + display - 1281) and their 0175 plus footprint; pads use the new types.
--   Maps are found by internal_name. Guarded: the catalog rows by id, each spawn by (gameobject_id, map, x, y), so re-running
--   inserts nothing.

INSERT INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`)
SELECT `v`.`id`, `v`.`display_id`, NULL, 0, 3
FROM (
	SELECT 1079 AS `id`, 1297 AS `display_id`
	UNION ALL SELECT 1080, 1298
	UNION ALL SELECT 1081, 1299
	UNION ALL SELECT 1082, 1300
	UNION ALL SELECT 1083, 1301
) AS `v`
WHERE NOT EXISTS (SELECT 1 FROM `gameobjects` AS `g` WHERE `g`.`id` = `v`.`id`);

INSERT INTO `gameobject_spawns` (`gameobject_id`, `map_id`, `x_pos`, `y_pos`)
SELECT `v`.`gid`, `m`.`id`, `v`.`x`, `v`.`y`
FROM (
	SELECT 1079 AS `gid`, 'travelerzone' AS `map`, 135 AS `x`, 38 AS `y`
	UNION ALL SELECT 1083, 'travelerzone', 81, 76
	UNION ALL SELECT 1082, 'travelerzone', 128, 79
	UNION ALL SELECT 1067, 'travelerzone', 81, 67
	UNION ALL SELECT 1071, 'travelerzone', 81, 84
	UNION ALL SELECT 1065, 'travelerzone', 93, 75
	UNION ALL SELECT 1069, 'travelerzone', 68, 76
	UNION ALL SELECT 1077, 'travelerzone', 116, 80
	UNION ALL SELECT 1075, 'travelerzone', 129, 71
	UNION ALL SELECT 1073, 'travelerzone', 141, 79
	UNION ALL SELECT 1071, 'travelerzone', 128, 88
	UNION ALL SELECT 1079, 'afarm', 45, 101
	UNION ALL SELECT 1079, 'aresdencity', 140, 49
	UNION ALL SELECT 1079, 'aresdencity', 172, 145
	UNION ALL SELECT 1079, 'aresdencity', 141, 205
	UNION ALL SELECT 1079, 'aresdencity', 117, 245
	UNION ALL SELECT 1079, 'aresdencity', 69, 126
) AS `v`
	JOIN `maps` AS `m` ON `m`.`internal_name` = `v`.`map`
WHERE NOT EXISTS (
	SELECT 1 FROM `gameobject_spawns` AS `s`
	WHERE `s`.`gameobject_id` = `v`.`gid` AND `s`.`map_id` = `m`.`id` AND `s`.`x_pos` = `v`.`x` AND `s`.`y_pos` = `v`.`y`
);
