-- release: 0.4.5-alpha
-- The user authored two client-local overrides (bin/client/dev/, 2026-10-29: "Yes, make them live"); this makes them world data.
-- 1) The Aresden farm (afarm) barracks entrance into abarrackslv1rm1 (28,43) moves: the tiles 55,132 / 55,133 / 54,133 go,
--    55,131 and 54,132 are added, 53,133 stays.
-- 2) Object type 56 (the Aresden barracks) gains three blocked footprint tiles, (7,5), (7,6) and (8,5): 294 -> 297 tiles.
--    Not the generator's whole-table form (HB-0756): the override file carries one entry and the live table holds many more.
-- Each statement is guarded, so re-running converges: the DELETEs match the exact row, the INSERTs do nothing if it exists.

DELETE `t` FROM `map_teleports` AS `t`
	JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` AND `s`.`internal_name` = 'afarm'
	JOIN `maps` AS `d` ON `d`.`id` = `t`.`dest_map_id` AND `d`.`internal_name` = 'abarrackslv1rm1'
WHERE `t`.`dest_x` = 28 AND `t`.`dest_y` = 43
	AND (`t`.`source_x`, `t`.`source_y`) IN ((55, 132), (55, 133), (54, 133));

INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`)
SELECT `s`.`id`, `v`.`sx`, `v`.`sy`, `d`.`id`, 28, 43
FROM (SELECT 55 AS `sx`, 131 AS `sy` UNION ALL SELECT 54, 132) AS `v`
	JOIN `maps` AS `s` ON `s`.`internal_name` = 'afarm'
	JOIN `maps` AS `d` ON `d`.`internal_name` = 'abarrackslv1rm1'
WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` AS `t` WHERE `t`.`source_map_id` = `s`.`id` AND `t`.`source_x` = `v`.`sx` AND `t`.`source_y` = `v`.`sy`);

INSERT INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`)
SELECT `g`.`id`, `v`.`dx`, `v`.`dy`
FROM (SELECT 7 AS `dx`, 5 AS `dy` UNION ALL SELECT 7, 6 UNION ALL SELECT 8, 5) AS `v`
	JOIN `gameobjects` AS `g` ON `g`.`id` = 56
WHERE NOT EXISTS (SELECT 1 FROM `gameobject_footprints` AS `f` WHERE `f`.`gameobject_id` = `g`.`id` AND `f`.`dx` = `v`.`dx` AND `f`.`dy` = `v`.`dy`);
