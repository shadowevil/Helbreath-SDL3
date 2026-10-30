-- release: 0.4.5-alpha
-- Match Elvine to Aresden (user ruling, 2026-10-29). 0171 moved the Aresden barracks entrance to a diagonal and added
-- footprint tiles to object 56 (the barracks); object 56 is also placed on the Elvine farm (efarm, map 34, at 88,142),
-- where those tiles now cover the barracks teleports and the map refuses to load. The efarm door takes the same diagonal
-- relative to the building: 95,147 / 95,148 / 96,147 / 97,148 go, 95,149 comes in, to ebarrackslv1rm1 (28,43).
-- 96,148 and 97,147 stay, so the result is exactly 95,149 / 96,148 / 97,147.
-- Each statement is guarded, so re-running converges: the DELETEs match the exact row, the INSERT does nothing if it exists.

DELETE `t` FROM `map_teleports` AS `t`
	JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` AND `s`.`internal_name` = 'efarm'
	JOIN `maps` AS `d` ON `d`.`id` = `t`.`dest_map_id` AND `d`.`internal_name` = 'ebarrackslv1rm1'
WHERE `t`.`dest_x` = 28 AND `t`.`dest_y` = 43
	AND (`t`.`source_x`, `t`.`source_y`) IN ((95, 147), (95, 148), (96, 147), (97, 148));

INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`)
SELECT `s`.`id`, `v`.`sx`, `v`.`sy`, `d`.`id`, 28, 43
FROM (SELECT 95 AS `sx`, 149 AS `sy`) AS `v`
	JOIN `maps` AS `s` ON `s`.`internal_name` = 'efarm'
	JOIN `maps` AS `d` ON `d`.`internal_name` = 'ebarrackslv1rm1'
WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` AS `t` WHERE `t`.`source_map_id` = `s`.`id` AND `t`.`source_x` = `v`.`sx` AND `t`.`source_y` = `v`.`sy`);
