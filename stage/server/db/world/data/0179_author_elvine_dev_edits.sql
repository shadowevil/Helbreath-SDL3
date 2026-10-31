-- release: 0.4.5-alpha
-- The user's dev Object Editor edits to elvinecity and efarm become world data (user, 2026-10-31: "I have authored some changes to
--   elvinecity and elvine farm. Please add them." - the fence placements, display ids 154 and 696, were dropped by the user: "It's a
--   fence object, which, my edits blocked the road"). Three parts. Every spawn is keyed by (map internal_name, gameobject_id, x, y),
--   never by spawn id (ids differ per environment); each key proven to match exactly one row on DEV.
-- 1) Placements, seven new spawns: ground pad 1079 (0177) at elvinecity (243,129) (171,145) (159,57) (159,249) and efarm (117,157);
--   type 155 (display 431) at elvinecity (21,215); type 335 (display 692) at elvinecity (20,213). Guarded by NOT EXISTS, so a re-run
--   inserts nothing. The editor also placed 431 at (20,214): type 155 already sits there, so that placement is already satisfied and
--   the matching removal override is not applied either - the net end state is the one existing spawn, no delete-then-insert churn.
-- 2) Spawn overrides on existing elvinecity spawns: thirteen removed and one moved (display 241, type 18, from (21,216) to (24,209)).
--   A re-run finds nothing at the old keys. The move is skipped if a type 18 spawn already sits at the new tile.
-- (The two self-reading guards use DISTINCT derived tables so MySQL materializes them and never raises error 1093.)
-- 3) Footprint: gameobjects 44 (display 1015, the only type on that display id) gets the dev-edited tile set, 77 tiles (3 more than
--   before). Replace = guarded delete (only when the stored set differs: tile count not 77 or a tile missing) plus insert of any
--   missing tile, so a re-run changes nothing.

INSERT INTO `gameobject_spawns` (`gameobject_id`, `map_id`, `x_pos`, `y_pos`)
SELECT `v`.`gid`, `m`.`id`, `v`.`x`, `v`.`y`
FROM (
	SELECT 1079 AS `gid`, 'elvinecity' AS `map`, 243 AS `x`, 129 AS `y`
	UNION ALL SELECT 1079, 'elvinecity', 171, 145
	UNION ALL SELECT 1079, 'elvinecity', 159, 57
	UNION ALL SELECT 1079, 'elvinecity', 159, 249
	UNION ALL SELECT 155, 'elvinecity', 21, 215
	UNION ALL SELECT 335, 'elvinecity', 20, 213
	UNION ALL SELECT 1079, 'efarm', 117, 157
) AS `v`
JOIN `maps` AS `m` ON `m`.`internal_name` = `v`.`map`
WHERE NOT EXISTS (
	SELECT 1 FROM `gameobject_spawns` AS `s`
	WHERE `s`.`gameobject_id` = `v`.`gid` AND `s`.`map_id` = `m`.`id` AND `s`.`x_pos` = `v`.`x` AND `s`.`y_pos` = `v`.`y`
);

DELETE FROM `gameobject_spawns`
WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvinecity')
AND (`gameobject_id`, `x_pos`, `y_pos`) IN (
	(327, 20, 50),
	(68, 20, 96),
	(155, 19, 95),
	(155, 19, 94),
	(163, 20, 135),
	(94, 20, 143),
	(94, 19, 142),
	(71, 20, 159),
	(71, 20, 158),
	(71, 19, 158),
	(333, 24, 195),
	(69, 23, 215),
	(335, 20, 215)
);

UPDATE `gameobject_spawns`
SET `x_pos` = 24, `y_pos` = 209
WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvinecity')
AND `gameobject_id` = 18 AND `x_pos` = 21 AND `y_pos` = 216
AND NOT EXISTS (
	SELECT 1 FROM (SELECT DISTINCT `gameobject_id`, `map_id`, `x_pos`, `y_pos` FROM `gameobject_spawns`) AS `t`
	WHERE `t`.`gameobject_id` = 18 AND `t`.`x_pos` = 24 AND `t`.`y_pos` = 209
	AND `t`.`map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvinecity')
);

DELETE FROM `gameobject_footprints`
WHERE `gameobject_id` = 44
AND (
	(SELECT COUNT(*) FROM (SELECT DISTINCT `gameobject_id`, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 44) AS `c`) <> 77
	OR (`dx`, `dy`) NOT IN (
		(-2, -4),
		(-1, -4),
		(0, -4),
		(1, -4),
		(2, -4),
		(3, -4),
		(-4, -3),
		(-3, -3),
		(-2, -3),
		(-1, -3),
		(0, -3),
		(1, -3),
		(2, -3),
		(3, -3),
		(4, -3),
		(5, -3),
		(-6, -2),
		(-5, -2),
		(-4, -2),
		(-3, -2),
		(-2, -2),
		(-1, -2),
		(0, -2),
		(1, -2),
		(2, -2),
		(3, -2),
		(4, -2),
		(5, -2),
		(6, -2),
		(7, -2),
		(-6, -1),
		(-3, -1),
		(-2, -1),
		(-1, -1),
		(0, -1),
		(1, -1),
		(2, -1),
		(3, -1),
		(4, -1),
		(5, -1),
		(6, -1),
		(7, -1),
		(-6, 0),
		(-3, 0),
		(-2, 0),
		(-1, 0),
		(0, 0),
		(1, 0),
		(2, 0),
		(3, 0),
		(4, 0),
		(5, 0),
		(6, 0),
		(-6, 1),
		(-5, 1),
		(-2, 1),
		(-1, 1),
		(0, 1),
		(1, 1),
		(2, 1),
		(3, 1),
		(4, 1),
		(5, 1),
		(-5, 2),
		(-4, 2),
		(-1, 2),
		(0, 2),
		(1, 2),
		(2, 2),
		(3, 2),
		(-4, 3),
		(-3, 3),
		(-1, 3),
		(0, 3),
		(1, 3),
		(2, 3),
		(-3, 4)
	)
);

INSERT INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`)
SELECT 44, `v`.`dx`, `v`.`dy`
FROM (
	SELECT -2 AS `dx`, -4 AS `dy`
	UNION ALL SELECT -1, -4
	UNION ALL SELECT 0, -4
	UNION ALL SELECT 1, -4
	UNION ALL SELECT 2, -4
	UNION ALL SELECT 3, -4
	UNION ALL SELECT -4, -3
	UNION ALL SELECT -3, -3
	UNION ALL SELECT -2, -3
	UNION ALL SELECT -1, -3
	UNION ALL SELECT 0, -3
	UNION ALL SELECT 1, -3
	UNION ALL SELECT 2, -3
	UNION ALL SELECT 3, -3
	UNION ALL SELECT 4, -3
	UNION ALL SELECT 5, -3
	UNION ALL SELECT -6, -2
	UNION ALL SELECT -5, -2
	UNION ALL SELECT -4, -2
	UNION ALL SELECT -3, -2
	UNION ALL SELECT -2, -2
	UNION ALL SELECT -1, -2
	UNION ALL SELECT 0, -2
	UNION ALL SELECT 1, -2
	UNION ALL SELECT 2, -2
	UNION ALL SELECT 3, -2
	UNION ALL SELECT 4, -2
	UNION ALL SELECT 5, -2
	UNION ALL SELECT 6, -2
	UNION ALL SELECT 7, -2
	UNION ALL SELECT -6, -1
	UNION ALL SELECT -3, -1
	UNION ALL SELECT -2, -1
	UNION ALL SELECT -1, -1
	UNION ALL SELECT 0, -1
	UNION ALL SELECT 1, -1
	UNION ALL SELECT 2, -1
	UNION ALL SELECT 3, -1
	UNION ALL SELECT 4, -1
	UNION ALL SELECT 5, -1
	UNION ALL SELECT 6, -1
	UNION ALL SELECT 7, -1
	UNION ALL SELECT -6, 0
	UNION ALL SELECT -3, 0
	UNION ALL SELECT -2, 0
	UNION ALL SELECT -1, 0
	UNION ALL SELECT 0, 0
	UNION ALL SELECT 1, 0
	UNION ALL SELECT 2, 0
	UNION ALL SELECT 3, 0
	UNION ALL SELECT 4, 0
	UNION ALL SELECT 5, 0
	UNION ALL SELECT 6, 0
	UNION ALL SELECT -6, 1
	UNION ALL SELECT -5, 1
	UNION ALL SELECT -2, 1
	UNION ALL SELECT -1, 1
	UNION ALL SELECT 0, 1
	UNION ALL SELECT 1, 1
	UNION ALL SELECT 2, 1
	UNION ALL SELECT 3, 1
	UNION ALL SELECT 4, 1
	UNION ALL SELECT 5, 1
	UNION ALL SELECT -5, 2
	UNION ALL SELECT -4, 2
	UNION ALL SELECT -1, 2
	UNION ALL SELECT 0, 2
	UNION ALL SELECT 1, 2
	UNION ALL SELECT 2, 2
	UNION ALL SELECT 3, 2
	UNION ALL SELECT -4, 3
	UNION ALL SELECT -3, 3
	UNION ALL SELECT -1, 3
	UNION ALL SELECT 0, 3
	UNION ALL SELECT 1, 3
	UNION ALL SELECT 2, 3
	UNION ALL SELECT -3, 4
) AS `v`
WHERE NOT EXISTS (
	SELECT 1 FROM `gameobject_footprints` AS `f`
	WHERE `f`.`gameobject_id` = 44 AND `f`.`dx` = `v`.`dx` AND `f`.`dy` = `v`.`dy`
);
