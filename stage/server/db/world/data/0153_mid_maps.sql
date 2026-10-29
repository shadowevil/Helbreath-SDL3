-- release: 0.4.5-alpha
-- HB-0760: four roads between the towns and the Middle Land: aremidl, aremidr, elvmidl, elvmidr (user ruling 2026-10-28). The 1999 2.03
--   server configs had them as maps whose exits lead on to the Middle Land; the 2.03 links INTO them were gone, so the direct town <-> Middle
--   Land links this remake had are rerouted through them. Their .map files are already in stage/shared/maps (130x130).
-- 1) maps rows (damage allowed, like the other outdoor hunting maps), enUS names, one spawn point each (the 1999 initial-point).
-- 2) map_teleports: the eight pads that used to cross directly now lead into the matching road (same source tiles, arrival 3-5 tiles inside
--    the road's matching exit pads), and each road's own exit pads lead out to the old destinations (same dest coordinates as before).
-- 3) gameobject_spawns: the 1999 object layer of each road (working/old_maps/2.02/<name>.amd), mapped (object_id, frame) -> display_id
--    through object_registry.json, then to the gameobjects row of that display_id with no colour, as the original maps' objects were.
-- 4) map_creature_limits by curve C (0030), walkable = terrain neither blocked nor water, objects counted as stripped. No creature spawns yet.
-- Every statement is guarded, so re-running adds nothing. Maps are found by internal_name; no id is hard-coded.

INSERT INTO `maps` (`internal_name`, `layout_map_id`, `active`, `damage_allowed`, `rock_density`, `rock_tier`)
SELECT `v`.`n`, NULL, 1, 1, 0, 0 FROM (VALUES ROW('aremidl'), ROW('aremidr'), ROW('elvmidl'), ROW('elvmidr')) AS `v`(`n`)
WHERE NOT EXISTS (SELECT 1 FROM `maps` AS `x` WHERE `x`.`internal_name` = `v`.`n`);

INSERT IGNORE INTO `localization` (`key`, `locale`, `text`) VALUES
('map.aremidl.name', 'enUS', 'Aresden West Road'),
('map.aremidr.name', 'enUS', 'Aresden East Road'),
('map.elvmidl.name', 'enUS', 'Elvine West Road'),
('map.elvmidr.name', 'enUS', 'Elvine East Road');

INSERT INTO `map_spawn_points` (`map_id`, `point_index`, `x`, `y`, `direction`)
SELECT `m`.`id`, 1, `v`.`x`, `v`.`y`, 4 FROM `maps` AS `m` JOIN (VALUES ROW('aremidl', 52, 65), ROW('aremidr', 47, 71), ROW('elvmidl', 52, 61), ROW('elvmidr', 52, 60)) AS `v`(`n`, `x`, `y`) ON `v`.`n` = `m`.`internal_name`
WHERE NOT EXISTS (SELECT 1 FROM `map_spawn_points` AS `s` WHERE `s`.`map_id` = `m`.`id`);

-- Reroute the eight direct pads: only the destination changes.
UPDATE `map_teleports` AS `t` JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` JOIN `maps` AS `d` ON `d`.`id` = `t`.`dest_map_id` JOIN `maps` AS `n` ON `n`.`internal_name` = 'aremidl'
SET `t`.`dest_map_id` = `n`.`id`, `t`.`dest_x` = 59, `t`.`dest_y` = 106
WHERE `s`.`internal_name` = 'aresden' AND `d`.`internal_name` = 'middleland' AND `t`.`source_y` = 20 AND `t`.`source_x` BETWEEN 27 AND 35 AND `t`.`dest_x` = 152 AND `t`.`dest_y` = 500;
UPDATE `map_teleports` AS `t` JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` JOIN `maps` AS `d` ON `d`.`id` = `t`.`dest_map_id` JOIN `maps` AS `n` ON `n`.`internal_name` = 'aremidr'
SET `t`.`dest_map_id` = `n`.`id`, `t`.`dest_x` = 56, `t`.`dest_y` = 106
WHERE `s`.`internal_name` = 'aresden' AND `d`.`internal_name` = 'middleland' AND `t`.`source_y` = 20 AND `t`.`source_x` BETWEEN 258 AND 266 AND `t`.`dest_x` = 353 AND `t`.`dest_y` = 500;
UPDATE `map_teleports` AS `t` JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` JOIN `maps` AS `d` ON `d`.`id` = `t`.`dest_map_id` JOIN `maps` AS `n` ON `n`.`internal_name` = 'elvmidl'
SET `t`.`dest_map_id` = `n`.`id`, `t`.`dest_x` = 56, `t`.`dest_y` = 23
WHERE `s`.`internal_name` = 'elvine' AND `d`.`internal_name` = 'middleland' AND `t`.`source_y` = 277 AND `t`.`source_x` BETWEEN 21 AND 26 AND `t`.`dest_x` = 103 AND `t`.`dest_y` = 23;
UPDATE `map_teleports` AS `t` JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` JOIN `maps` AS `d` ON `d`.`id` = `t`.`dest_map_id` JOIN `maps` AS `n` ON `n`.`internal_name` = 'elvmidr'
SET `t`.`dest_map_id` = `n`.`id`, `t`.`dest_x` = 58, `t`.`dest_y` = 23
WHERE `s`.`internal_name` = 'elvine' AND `d`.`internal_name` = 'middleland' AND `t`.`source_y` = 274 AND `t`.`source_x` BETWEEN 250 AND 257 AND `t`.`dest_x` = 314 AND `t`.`dest_y` = 23;
UPDATE `map_teleports` AS `t` JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` JOIN `maps` AS `d` ON `d`.`id` = `t`.`dest_map_id` JOIN `maps` AS `n` ON `n`.`internal_name` = 'aremidl'
SET `t`.`dest_map_id` = `n`.`id`, `t`.`dest_x` = 59, `t`.`dest_y` = 23
WHERE `s`.`internal_name` = 'middleland' AND `d`.`internal_name` = 'aresden' AND `t`.`source_y` = 503 AND `t`.`source_x` BETWEEN 147 AND 158 AND `t`.`dest_x` = 31 AND `t`.`dest_y` = 28;
UPDATE `map_teleports` AS `t` JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` JOIN `maps` AS `d` ON `d`.`id` = `t`.`dest_map_id` JOIN `maps` AS `n` ON `n`.`internal_name` = 'aremidr'
SET `t`.`dest_map_id` = `n`.`id`, `t`.`dest_x` = 53, `t`.`dest_y` = 23
WHERE `s`.`internal_name` = 'middleland' AND `d`.`internal_name` = 'aresden' AND `t`.`source_y` = 503 AND `t`.`source_x` BETWEEN 344 AND 356 AND `t`.`dest_x` = 259 AND `t`.`dest_y` = 23;
UPDATE `map_teleports` AS `t` JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` JOIN `maps` AS `d` ON `d`.`id` = `t`.`dest_map_id` JOIN `maps` AS `n` ON `n`.`internal_name` = 'elvmidl'
SET `t`.`dest_map_id` = `n`.`id`, `t`.`dest_x` = 49, `t`.`dest_y` = 106
WHERE `s`.`internal_name` = 'middleland' AND `d`.`internal_name` = 'elvine' AND `t`.`source_y` = 20 AND `t`.`source_x` BETWEEN 99 AND 107 AND `t`.`dest_x` = 27 AND `t`.`dest_y` = 271;
UPDATE `map_teleports` AS `t` JOIN `maps` AS `s` ON `s`.`id` = `t`.`source_map_id` JOIN `maps` AS `d` ON `d`.`id` = `t`.`dest_map_id` JOIN `maps` AS `n` ON `n`.`internal_name` = 'elvmidr'
SET `t`.`dest_map_id` = `n`.`id`, `t`.`dest_x` = 63, `t`.`dest_y` = 106
WHERE `s`.`internal_name` = 'middleland' AND `d`.`internal_name` = 'elvine' AND `t`.`source_y` = 20 AND `t`.`source_x` BETWEEN 309 AND 320 AND `t`.`dest_x` = 254 AND `t`.`dest_y` = 267;

-- The roads' own exit pads: one row per tile, like every other pad.
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`)
SELECT `s`.`id`, `v`.`sx`, `v`.`sy`, `d`.`id`, `v`.`dx`, `v`.`dy` FROM (VALUES
	ROW('aremidl', 54, 109, 'aresden', 31, 28),
	ROW('aremidl', 55, 109, 'aresden', 31, 28),
	ROW('aremidl', 56, 109, 'aresden', 31, 28),
	ROW('aremidl', 57, 109, 'aresden', 31, 28),
	ROW('aremidl', 58, 109, 'aresden', 31, 28),
	ROW('aremidl', 59, 109, 'aresden', 31, 28),
	ROW('aremidl', 60, 109, 'aresden', 31, 28),
	ROW('aremidl', 61, 109, 'aresden', 31, 28),
	ROW('aremidl', 62, 109, 'aresden', 31, 28),
	ROW('aremidl', 63, 109, 'aresden', 31, 28),
	ROW('aremidl', 64, 109, 'aresden', 31, 28),
	ROW('aremidl', 65, 109, 'aresden', 31, 28),
	ROW('aremidl', 54, 20, 'middleland', 152, 500),
	ROW('aremidl', 55, 20, 'middleland', 152, 500),
	ROW('aremidl', 56, 20, 'middleland', 152, 500),
	ROW('aremidl', 57, 20, 'middleland', 152, 500),
	ROW('aremidl', 58, 20, 'middleland', 152, 500),
	ROW('aremidl', 59, 20, 'middleland', 152, 500),
	ROW('aremidl', 60, 20, 'middleland', 152, 500),
	ROW('aremidl', 61, 20, 'middleland', 152, 500),
	ROW('aremidl', 62, 20, 'middleland', 152, 500),
	ROW('aremidl', 63, 20, 'middleland', 152, 500),
	ROW('aremidl', 64, 20, 'middleland', 152, 500),
	ROW('aremidl', 65, 20, 'middleland', 152, 500),
	ROW('aremidr', 47, 109, 'aresden', 259, 23),
	ROW('aremidr', 48, 109, 'aresden', 259, 23),
	ROW('aremidr', 49, 109, 'aresden', 259, 23),
	ROW('aremidr', 50, 109, 'aresden', 259, 23),
	ROW('aremidr', 51, 109, 'aresden', 259, 23),
	ROW('aremidr', 52, 109, 'aresden', 259, 23),
	ROW('aremidr', 53, 109, 'aresden', 259, 23),
	ROW('aremidr', 54, 109, 'aresden', 259, 23),
	ROW('aremidr', 55, 109, 'aresden', 259, 23),
	ROW('aremidr', 56, 109, 'aresden', 259, 23),
	ROW('aremidr', 57, 109, 'aresden', 259, 23),
	ROW('aremidr', 58, 109, 'aresden', 259, 23),
	ROW('aremidr', 59, 109, 'aresden', 259, 23),
	ROW('aremidr', 60, 109, 'aresden', 259, 23),
	ROW('aremidr', 61, 109, 'aresden', 259, 23),
	ROW('aremidr', 62, 109, 'aresden', 259, 23),
	ROW('aremidr', 63, 109, 'aresden', 259, 23),
	ROW('aremidr', 64, 109, 'aresden', 259, 23),
	ROW('aremidr', 65, 109, 'aresden', 259, 23),
	ROW('aremidr', 47, 20, 'middleland', 353, 500),
	ROW('aremidr', 48, 20, 'middleland', 353, 500),
	ROW('aremidr', 49, 20, 'middleland', 353, 500),
	ROW('aremidr', 50, 20, 'middleland', 353, 500),
	ROW('aremidr', 51, 20, 'middleland', 353, 500),
	ROW('aremidr', 52, 20, 'middleland', 353, 500),
	ROW('aremidr', 53, 20, 'middleland', 353, 500),
	ROW('aremidr', 54, 20, 'middleland', 353, 500),
	ROW('aremidr', 55, 20, 'middleland', 353, 500),
	ROW('aremidr', 56, 20, 'middleland', 353, 500),
	ROW('aremidr', 57, 20, 'middleland', 353, 500),
	ROW('aremidr', 58, 20, 'middleland', 353, 500),
	ROW('aremidr', 59, 20, 'middleland', 353, 500),
	ROW('elvmidl', 45, 20, 'elvine', 27, 271),
	ROW('elvmidl', 46, 20, 'elvine', 27, 271),
	ROW('elvmidl', 47, 20, 'elvine', 27, 271),
	ROW('elvmidl', 48, 20, 'elvine', 27, 271),
	ROW('elvmidl', 49, 20, 'elvine', 27, 271),
	ROW('elvmidl', 50, 20, 'elvine', 27, 271),
	ROW('elvmidl', 51, 20, 'elvine', 27, 271),
	ROW('elvmidl', 52, 20, 'elvine', 27, 271),
	ROW('elvmidl', 53, 20, 'elvine', 27, 271),
	ROW('elvmidl', 54, 20, 'elvine', 27, 271),
	ROW('elvmidl', 55, 20, 'elvine', 27, 271),
	ROW('elvmidl', 56, 20, 'elvine', 27, 271),
	ROW('elvmidl', 57, 20, 'elvine', 27, 271),
	ROW('elvmidl', 58, 20, 'elvine', 27, 271),
	ROW('elvmidl', 59, 20, 'elvine', 27, 271),
	ROW('elvmidl', 60, 20, 'elvine', 27, 271),
	ROW('elvmidl', 61, 20, 'elvine', 27, 271),
	ROW('elvmidl', 62, 20, 'elvine', 27, 271),
	ROW('elvmidl', 63, 20, 'elvine', 27, 271),
	ROW('elvmidl', 64, 20, 'elvine', 27, 271),
	ROW('elvmidl', 65, 20, 'elvine', 27, 271),
	ROW('elvmidl', 66, 20, 'elvine', 27, 271),
	ROW('elvmidl', 67, 20, 'elvine', 27, 271),
	ROW('elvmidl', 68, 20, 'elvine', 27, 271),
	ROW('elvmidl', 43, 109, 'middleland', 103, 23),
	ROW('elvmidl', 44, 109, 'middleland', 103, 23),
	ROW('elvmidl', 45, 109, 'middleland', 103, 23),
	ROW('elvmidl', 46, 109, 'middleland', 103, 23),
	ROW('elvmidl', 47, 109, 'middleland', 103, 23),
	ROW('elvmidl', 48, 109, 'middleland', 103, 23),
	ROW('elvmidl', 49, 109, 'middleland', 103, 23),
	ROW('elvmidl', 50, 109, 'middleland', 103, 23),
	ROW('elvmidr', 51, 20, 'elvine', 254, 267),
	ROW('elvmidr', 52, 20, 'elvine', 254, 267),
	ROW('elvmidr', 53, 20, 'elvine', 254, 267),
	ROW('elvmidr', 54, 20, 'elvine', 254, 267),
	ROW('elvmidr', 55, 20, 'elvine', 254, 267),
	ROW('elvmidr', 56, 20, 'elvine', 254, 267),
	ROW('elvmidr', 57, 20, 'elvine', 254, 267),
	ROW('elvmidr', 58, 20, 'elvine', 254, 267),
	ROW('elvmidr', 59, 20, 'elvine', 254, 267),
	ROW('elvmidr', 60, 20, 'elvine', 254, 267),
	ROW('elvmidr', 61, 20, 'elvine', 254, 267),
	ROW('elvmidr', 62, 20, 'elvine', 254, 267),
	ROW('elvmidr', 63, 20, 'elvine', 254, 267),
	ROW('elvmidr', 64, 20, 'elvine', 254, 267),
	ROW('elvmidr', 65, 20, 'elvine', 254, 267),
	ROW('elvmidr', 55, 109, 'middleland', 314, 23),
	ROW('elvmidr', 56, 109, 'middleland', 314, 23),
	ROW('elvmidr', 57, 109, 'middleland', 314, 23),
	ROW('elvmidr', 58, 109, 'middleland', 314, 23),
	ROW('elvmidr', 59, 109, 'middleland', 314, 23),
	ROW('elvmidr', 60, 109, 'middleland', 314, 23),
	ROW('elvmidr', 61, 109, 'middleland', 314, 23),
	ROW('elvmidr', 62, 109, 'middleland', 314, 23),
	ROW('elvmidr', 63, 109, 'middleland', 314, 23),
	ROW('elvmidr', 64, 109, 'middleland', 314, 23),
	ROW('elvmidr', 65, 109, 'middleland', 314, 23),
	ROW('elvmidr', 66, 109, 'middleland', 314, 23),
	ROW('elvmidr', 67, 109, 'middleland', 314, 23),
	ROW('elvmidr', 68, 109, 'middleland', 314, 23),
	ROW('elvmidr', 69, 109, 'middleland', 314, 23),
	ROW('elvmidr', 70, 109, 'middleland', 314, 23),
	ROW('elvmidr', 71, 109, 'middleland', 314, 23)
) AS `v`(`sn`, `sx`, `sy`, `dn`, `dx`, `dy`) JOIN `maps` AS `s` ON `s`.`internal_name` = `v`.`sn` JOIN `maps` AS `d` ON `d`.`internal_name` = `v`.`dn`
WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` AS `t` WHERE `t`.`source_map_id` = `s`.`id` AND `t`.`source_x` = `v`.`sx` AND `t`.`source_y` = `v`.`sy`);

-- aremidl: 48 objects from the 1999 object layer.
INSERT INTO `gameobject_spawns` (`gameobject_id`, `map_id`, `x_pos`, `y_pos`)
SELECT `g`.`id`, `m`.`id`, `v`.`x`, `v`.`y` FROM `maps` AS `m` JOIN (VALUES
	ROW(195, 42, 0),
	ROW(196, 43, 0),
	ROW(197, 44, 0),
	ROW(209, 45, 0),
	ROW(210, 46, 0),
	ROW(211, 47, 0),
	ROW(199, 42, 1),
	ROW(200, 43, 1),
	ROW(201, 44, 1),
	ROW(214, 45, 1),
	ROW(215, 46, 1),
	ROW(216, 47, 1),
	ROW(213, 60, 3),
	ROW(232, 42, 4),
	ROW(233, 43, 4),
	ROW(234, 44, 4),
	ROW(212, 58, 4),
	ROW(238, 42, 5),
	ROW(239, 43, 5),
	ROW(240, 44, 5),
	ROW(181, 42, 6),
	ROW(182, 43, 6),
	ROW(183, 44, 6),
	ROW(190, 42, 7),
	ROW(191, 43, 7),
	ROW(192, 44, 7),
	ROW(96, 67, 8),
	ROW(433, 50, 9),
	ROW(154, 63, 12),
	ROW(95, 85, 16),
	ROW(46, 86, 17),
	ROW(213, 73, 18),
	ROW(41, 87, 18),
	ROW(11, 44, 21),
	ROW(130, 17, 24),
	ROW(259, 81, 42),
	ROW(36, 88, 54),
	ROW(88, 30, 57),
	ROW(212, 32, 58),
	ROW(64, 29, 69),
	ROW(70, 29, 77),
	ROW(64, 79, 79),
	ROW(259, 59, 87),
	ROW(88, 32, 90),
	ROW(259, 38, 90),
	ROW(95, 44, 99),
	ROW(261, 56, 111),
	ROW(88, 38, 122)
) AS `v`(`display_id`, `x`, `y`) JOIN `gameobjects` AS `g` ON `g`.`display_id` = `v`.`display_id` AND `g`.`color_id` IS NULL
WHERE `m`.`internal_name` = 'aremidl' AND NOT EXISTS (SELECT 1 FROM `gameobject_spawns` AS `e` WHERE `e`.`map_id` = `m`.`id`);

-- aremidr: 92 objects from the 1999 object layer.
INSERT INTO `gameobject_spawns` (`gameobject_id`, `map_id`, `x_pos`, `y_pos`)
SELECT `g`.`id`, `m`.`id`, `v`.`x`, `v`.`y` FROM `maps` AS `m` JOIN (VALUES
	ROW(186, 86, 2),
	ROW(193, 85, 3),
	ROW(46, 88, 4),
	ROW(198, 61, 7),
	ROW(431, 64, 12),
	ROW(95, 20, 14),
	ROW(64, 38, 15),
	ROW(212, 32, 19),
	ROW(259, 42, 19),
	ROW(36, 37, 20),
	ROW(41, 75, 23),
	ROW(241, 10, 26),
	ROW(64, 105, 31),
	ROW(64, 42, 36),
	ROW(95, 14, 37),
	ROW(276, 76, 37),
	ROW(98, 39, 38),
	ROW(99, 40, 38),
	ROW(100, 41, 38),
	ROW(101, 39, 39),
	ROW(102, 40, 39),
	ROW(103, 41, 39),
	ROW(54, 51, 41),
	ROW(39, 4, 46),
	ROW(40, 5, 46),
	ROW(47, 4, 47),
	ROW(48, 5, 47),
	ROW(65, 33, 48),
	ROW(66, 34, 48),
	ROW(71, 33, 49),
	ROW(72, 34, 49),
	ROW(95, 41, 49),
	ROW(42, 20, 51),
	ROW(185, 43, 54),
	ROW(186, 44, 54),
	ROW(185, 67, 54),
	ROW(186, 68, 54),
	ROW(60, 20, 55),
	ROW(193, 43, 55),
	ROW(194, 44, 55),
	ROW(193, 67, 55),
	ROW(194, 68, 55),
	ROW(57, 9, 57),
	ROW(58, 10, 57),
	ROW(59, 11, 57),
	ROW(61, 9, 58),
	ROW(62, 10, 58),
	ROW(63, 11, 58),
	ROW(11, 91, 59),
	ROW(46, 17, 60),
	ROW(64, 92, 60),
	ROW(70, 20, 63),
	ROW(65, 39, 64),
	ROW(66, 40, 64),
	ROW(25, 60, 64),
	ROW(26, 61, 64),
	ROW(71, 39, 65),
	ROW(72, 40, 65),
	ROW(31, 60, 65),
	ROW(32, 61, 65),
	ROW(41, 20, 66),
	ROW(424, 32, 66),
	ROW(425, 33, 66),
	ROW(37, 60, 66),
	ROW(38, 61, 66),
	ROW(429, 32, 67),
	ROW(430, 33, 67),
	ROW(20, 20, 68),
	ROW(1, 67, 72),
	ROW(2, 68, 72),
	ROW(3, 69, 72),
	ROW(4, 67, 73),
	ROW(5, 68, 73),
	ROW(6, 69, 73),
	ROW(213, 75, 73),
	ROW(261, 41, 74),
	ROW(96, 39, 75),
	ROW(259, 38, 76),
	ROW(96, 40, 76),
	ROW(24, 107, 80),
	ROW(130, 35, 81),
	ROW(36, 34, 83),
	ROW(60, 77, 88),
	ROW(64, 81, 99),
	ROW(42, 36, 108),
	ROW(70, 90, 109),
	ROW(27, 88, 112),
	ROW(28, 89, 112),
	ROW(33, 88, 113),
	ROW(34, 89, 113),
	ROW(95, 35, 117),
	ROW(261, 51, 118)
) AS `v`(`display_id`, `x`, `y`) JOIN `gameobjects` AS `g` ON `g`.`display_id` = `v`.`display_id` AND `g`.`color_id` IS NULL
WHERE `m`.`internal_name` = 'aremidr' AND NOT EXISTS (SELECT 1 FROM `gameobject_spawns` AS `e` WHERE `e`.`map_id` = `m`.`id`);

-- elvmidl: 1 objects from the 1999 object layer.
INSERT INTO `gameobject_spawns` (`gameobject_id`, `map_id`, `x_pos`, `y_pos`)
SELECT `g`.`id`, `m`.`id`, `v`.`x`, `v`.`y` FROM `maps` AS `m` JOIN (VALUES
	ROW(460, 30, 55)
) AS `v`(`display_id`, `x`, `y`) JOIN `gameobjects` AS `g` ON `g`.`display_id` = `v`.`display_id` AND `g`.`color_id` IS NULL
WHERE `m`.`internal_name` = 'elvmidl' AND NOT EXISTS (SELECT 1 FROM `gameobject_spawns` AS `e` WHERE `e`.`map_id` = `m`.`id`);

-- elvmidr: 40 objects from the 1999 object layer.
INSERT INTO `gameobject_spawns` (`gameobject_id`, `map_id`, `x_pos`, `y_pos`)
SELECT `g`.`id`, `m`.`id`, `v`.`x`, `v`.`y` FROM `maps` AS `m` JOIN (VALUES
	ROW(46, 24, 13),
	ROW(213, 76, 23),
	ROW(39, 4, 38),
	ROW(40, 5, 38),
	ROW(47, 4, 39),
	ROW(48, 5, 39),
	ROW(67, 3, 40),
	ROW(68, 4, 40),
	ROW(69, 5, 40),
	ROW(73, 3, 41),
	ROW(74, 4, 41),
	ROW(75, 5, 41),
	ROW(64, 21, 42),
	ROW(46, 85, 55),
	ROW(241, 85, 56),
	ROW(65, 15, 60),
	ROW(66, 16, 60),
	ROW(71, 15, 61),
	ROW(72, 16, 61),
	ROW(212, 17, 69),
	ROW(49, 13, 84),
	ROW(50, 14, 84),
	ROW(55, 13, 85),
	ROW(56, 14, 85),
	ROW(259, 77, 88),
	ROW(459, 42, 96),
	ROW(88, 93, 97),
	ROW(213, 48, 100),
	ROW(95, 48, 101),
	ROW(95, 77, 104),
	ROW(260, 56, 111),
	ROW(25, 96, 112),
	ROW(26, 97, 112),
	ROW(31, 96, 113),
	ROW(32, 97, 113),
	ROW(346, 61, 114),
	ROW(37, 96, 114),
	ROW(38, 97, 114),
	ROW(213, 49, 124),
	ROW(11, 66, 129)
) AS `v`(`display_id`, `x`, `y`) JOIN `gameobjects` AS `g` ON `g`.`display_id` = `v`.`display_id` AND `g`.`color_id` IS NULL
WHERE `m`.`internal_name` = 'elvmidr' AND NOT EXISTS (SELECT 1 FROM `gameobject_spawns` AS `e` WHERE `e`.`map_id` = `m`.`id`);

INSERT INTO `map_creature_limits` (`map_id`, `creature_limit`)
SELECT `m`.`id`, `v`.`l` FROM `maps` AS `m` JOIN (VALUES ROW('aremidl', 100), ROW('aremidr', 100), ROW('elvmidl', 100), ROW('elvmidr', 100)) AS `v`(`n`, `l`) ON `v`.`n` = `m`.`internal_name`
WHERE NOT EXISTS (SELECT 1 FROM `map_creature_limits` AS `c` WHERE `c`.`map_id` = `m`.`id`);
