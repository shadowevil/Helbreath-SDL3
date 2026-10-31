-- release: 0.4.5-alpha
-- HB-0799 (user, 2026-10-30): place the sixteen Silent Gods statues (0173, gameobjects 1063-1078) in one diagonal line in the
--   beginner zone, travelerzone (Crossroads, map 1, start spawn (134,37)). Aresien s..sw then Eldiniel s..sw, one per tile,
--   x+1 / y+1 each step from (120,51) to (135,66). Every tile is open, non-water ground in travelerzone.map, clear of every
--   existing object spawn and its footprint, and not the spawn tile. Ids are left to the table (live placements may exist).
-- Guarded per statue, so re-running converges.

INSERT INTO `gameobject_spawns` (`gameobject_id`, `map_id`, `x_pos`, `y_pos`)
SELECT `v`.`gid`, `m`.`id`, `v`.`x`, `v`.`y`
FROM (
	SELECT 1063 AS `gid`, 120 AS `x`, 51 AS `y`
	UNION ALL SELECT 1064, 121, 52
	UNION ALL SELECT 1065, 122, 53
	UNION ALL SELECT 1066, 123, 54
	UNION ALL SELECT 1067, 124, 55
	UNION ALL SELECT 1068, 125, 56
	UNION ALL SELECT 1069, 126, 57
	UNION ALL SELECT 1070, 127, 58
	UNION ALL SELECT 1071, 128, 59
	UNION ALL SELECT 1072, 129, 60
	UNION ALL SELECT 1073, 130, 61
	UNION ALL SELECT 1074, 131, 62
	UNION ALL SELECT 1075, 132, 63
	UNION ALL SELECT 1076, 133, 64
	UNION ALL SELECT 1077, 134, 65
	UNION ALL SELECT 1078, 135, 66
) AS `v`
	JOIN `maps` AS `m` ON `m`.`internal_name` = 'travelerzone'
WHERE NOT EXISTS (SELECT 1 FROM `gameobject_spawns` AS `s` WHERE `s`.`gameobject_id` = `v`.`gid` AND `s`.`map_id` = `m`.`id`);
