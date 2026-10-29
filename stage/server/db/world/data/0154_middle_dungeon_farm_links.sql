-- release: 0.4.5-alpha
-- HB-0760: the Middleland Dungeon (middled1n) is a battleground between the two farms (user, 2026-10-28; the 3.82 server
--   configs agree: elvfarm.txt and arefarm.TXT both enter it, middled1n.TXT exits to the farms). Our 1999 data had no Elvine
--   Farm entrance and sent both exits to the towns. This adds Elvine Farm's five entrance pads (arriving at the west end, 34,36)
--   and points the west exit at Elvine Farm (133,205) and the east exit at Aresden Farm (75,68), the 3.82 arrivals. Every
--   arrival was checked walkable on the current maps. Joined by internal_name, no ids. Re-running converges.

INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`)
SELECT `s`.`id`, `v`.`sx`, `v`.`sy`, `d`.`id`, `v`.`dx`, `v`.`dy` FROM (VALUES
	ROW('elvfarm', 138, 207, 'middled1n', 34, 36),
	ROW('elvfarm', 138, 206, 'middled1n', 34, 36),
	ROW('elvfarm', 139, 206, 'middled1n', 34, 36),
	ROW('elvfarm', 139, 205, 'middled1n', 34, 36),
	ROW('elvfarm', 140, 205, 'middled1n', 34, 36)
) AS `v`(`sn`, `sx`, `sy`, `dn`, `dx`, `dy`) JOIN `maps` AS `s` ON `s`.`internal_name` = `v`.`sn` JOIN `maps` AS `d` ON `d`.`internal_name` = `v`.`dn`
WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` AS `t` WHERE `t`.`source_map_id` = `s`.`id` AND `t`.`source_x` = `v`.`sx` AND `t`.`source_y` = `v`.`sy`);

-- West exit: Elvine town -> Elvine Farm.
UPDATE `map_teleports` AS `t` JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` JOIN `maps` AS `n` ON `n`.`internal_name` = 'elvfarm'
SET `t`.`dest_map_id` = `n`.`id`, `t`.`dest_x` = 133, `t`.`dest_y` = 205
WHERE `s`.`internal_name` = 'middled1n' AND `t`.`source_x` BETWEEN 31 AND 33 AND `t`.`source_y` BETWEEN 33 AND 34;

-- East exit: Aresden town -> Aresden Farm.
UPDATE `map_teleports` AS `t` JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` JOIN `maps` AS `n` ON `n`.`internal_name` = 'arefarm'
SET `t`.`dest_map_id` = `n`.`id`, `t`.`dest_x` = 75, `t`.`dest_y` = 68
WHERE `s`.`internal_name` = 'middled1n' AND `t`.`source_x` BETWEEN 183 AND 185 AND `t`.`source_y` BETWEEN 122 AND 123;
