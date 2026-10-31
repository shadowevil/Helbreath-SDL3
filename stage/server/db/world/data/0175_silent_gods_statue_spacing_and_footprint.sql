-- release: 0.4.5-alpha
-- HB-0799c (user, 2026-10-30): two parts.
-- 1) Spacing: "when we author them in the world, they need to sit at least 1-2 tiles apart from the other".
--   The statues are re-baked with a 45-degree base about 1.5 tiles wide, centred on the anchor tile, so the base overhangs half
--   a tile each side. 0174's line stepped one tile at a time, so neighbouring bases overlapped. The sixteen travelerzone
--   (Crossroads, map 1) spawns of gameobjects 1063-1078 move to one diagonal line stepping (-3,+3): two clear tiles between
--   statues, Aresien s..sw (1063-1070) then Eldiniel s..sw (1071-1078), from (126,37) to (81,82). The (+3,+3) direction has only
--   one open run on the map, 55 tiles from the old line, so the mirrored diagonal is used.
--   Every anchor and the eight tiles around it are open, non-water ground in travelerzone.map and clear of every other object
--   spawn and footprint tile and every teleport source or arrival on the map; no anchor is within 8 tiles of the start spawn (134,37).
--   Rows are moved, not re-created, so ids and any live placement stay; re-running sets the same values and changes nothing.
-- 2) Footprint (user, 2026-10-30, with a picture: "Essentially the footprint of the statue will be this"): each statue blocks a
--   plus, its anchor tile and the four orthogonal neighbours. 0173 gave (0,0); this adds (1,0), (-1,0), (0,1), (0,-1) for
--   gameobjects 1063-1078. The arms lie inside the eight-tile clearance checked in part 1, and at step (-3,+3) no two plus shapes touch,
--   not even at a corner. Guarded per tile, so re-running does nothing.

UPDATE `gameobject_spawns` AS `s`
	JOIN `maps` AS `m` ON `m`.`internal_name` = 'travelerzone' AND `s`.`map_id` = `m`.`id`
	JOIN (
		SELECT 1063 AS `gid`, 126 AS `x`, 37 AS `y`
		UNION ALL SELECT 1064, 123, 40
		UNION ALL SELECT 1065, 120, 43
		UNION ALL SELECT 1066, 117, 46
		UNION ALL SELECT 1067, 114, 49
		UNION ALL SELECT 1068, 111, 52
		UNION ALL SELECT 1069, 108, 55
		UNION ALL SELECT 1070, 105, 58
		UNION ALL SELECT 1071, 102, 61
		UNION ALL SELECT 1072, 99, 64
		UNION ALL SELECT 1073, 96, 67
		UNION ALL SELECT 1074, 93, 70
		UNION ALL SELECT 1075, 90, 73
		UNION ALL SELECT 1076, 87, 76
		UNION ALL SELECT 1077, 84, 79
		UNION ALL SELECT 1078, 81, 82
	) AS `v` ON `v`.`gid` = `s`.`gameobject_id`
SET `s`.`x_pos` = `v`.`x`, `s`.`y_pos` = `v`.`y`;

INSERT INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`)
SELECT `g`.`id`, `v`.`dx`, `v`.`dy`
FROM (SELECT 1 AS `dx`, 0 AS `dy` UNION ALL SELECT -1, 0 UNION ALL SELECT 0, 1 UNION ALL SELECT 0, -1) AS `v`
	JOIN `gameobjects` AS `g` ON `g`.`id` BETWEEN 1063 AND 1078
WHERE NOT EXISTS (SELECT 1 FROM `gameobject_footprints` AS `f` WHERE `f`.`gameobject_id` = `g`.`id` AND `f`.`dx` = `v`.`dx` AND `f`.`dy` = `v`.`dy`);
