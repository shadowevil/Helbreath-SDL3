-- release: 0.2.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0416 (user ruling 2026-10-08: "We need to try to match that of the original cap wise"): every map holds as many
-- creatures as it did in 1999. 1999 capped a map by `maximum-object` against ALL its living NPCs (fixed spots, random
-- mobs and their followers alike, `Game.cpp:8936` +1, `27019` -1): `MobGenerator` (`Game.cpp:25873`, every 600 ms,
-- `47099`) adds a random group while `maximum-object - 30` is above that total (`25893`, `25896`), and a spot-mob-generator
-- adds one mob while `maximum-object` is above it and the spot is under its own max (`26790-26793`). Ours counts the two
-- apart: a map's `map_random_spawn_rules.spawn_limit` counts random creatures and their followers only, each
-- `creature_spawns` row counts its own. So the random limit is `maximum-object - 30 - (the map's fixed spawn total)`,
-- which puts the live population at 1999's `maximum-object - 30`; where the 1999 spots alone outweigh that (druncncity,
-- abaddon, default) the spots stop at `maximum-object`, so their rows shrink to it and the random group goes.
-- The members, weights, followers, respawn_delay_ms and min_player_distance_tiles are untouched.
--
-- 1) random caps, 23 maps (new limit each): 2ndmiddle 250, aresden 396, aresdend1 150, areuni 320, btfield 870, dglv2 723, dglv3 670, dglv4 465, elvfarm 105, elvine 396, elvined1 150, elvuni 320, huntzone1 320, huntzone2 320, huntzone3 320, huntzone4 320, icebound 300, maze 10, middled1n 120, middled1x 120, toh1 270, toh2 170, toh3 108.
-- 2) dglv2: the 21 spot generators the 1999 seed skipped (their mob types 4, 5, 7, 8, 9 have no `Game.cpp:26798` case, so
--    1999 itself fell to `default: Orc`, `26806-26810`) become 21 fixed Orc spawns, ids 260-280, rect and cap from the
--    1999 line (`dglv2.txt:114-157`); the map's fixed total goes 87 -> 246, as in 1999.
-- 3) the inner barracks rooms (arebrk21/22, elvbrk21/22): 1999 held 30 Dummy + 50 Attack-Dummy (`*brk21.txt` spots 1 and 2);
--    0016 made the 30 Attack-Dummy and the second spot never imported. A fixed Attack-Dummy spawn of 50 each, ids 281-284.
-- 4) caps below the fixed total: abaddon 280 -> 200 (rows 14-24 scaled), default 120 slimes -> 48 (rows 76-81; guards and
--    the dev dummy untouched), druncncity 200 -> 100 (rows 103-106, 25 each) and its random rule and 5 members dropped.
-- Idempotent: absolute values and explicit-id merges, so a second run changes nothing.

-- 1) random caps
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 250 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = '2ndmiddle');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 396 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'aresden');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 150 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'aresdend1');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 320 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'areuni');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 870 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'btfield');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 723 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 670 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv3');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 465 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv4');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 105 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvfarm');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 396 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvine');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 150 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvined1');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 320 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvuni');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 320 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone1');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 320 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone2');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 320 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone3');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 320 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone4');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 300 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'icebound');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 10 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'maze');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 120 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'middled1n');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 120 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'middled1x');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 270 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'toh1');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 170 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'toh2');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 108 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'toh3');

-- 4) druncncity: the 1999 spots (200) outweigh maximum-object - 30 (70), so they stop at 100 and no random group ever fires
DELETE FROM `map_random_spawn_members` WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'druncncity');
DELETE FROM `map_random_spawn_rules` WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'druncncity');
UPDATE `creature_spawns` SET `spawn_limit` = 25 WHERE `id` IN (103, 104, 105, 106);

-- 4) abaddon: 280 -> 200 (the eight 20-spots to 14, the three 40-spots to 29, 29 and 30)
UPDATE `creature_spawns` SET `spawn_limit` = 14 WHERE `id` IN (14, 15, 16, 17, 18, 19, 20, 21);
UPDATE `creature_spawns` SET `spawn_limit` = 29 WHERE `id` IN (22, 23);
UPDATE `creature_spawns` SET `spawn_limit` = 30 WHERE `id` = 24;

-- 4) default: six 20-slime spots to 8 each, so the 1999 total is 50 (48 slimes + 2 guards)
UPDATE `creature_spawns` SET `spawn_limit` = 8 WHERE `id` IN (76, 77, 78, 79, 80, 81);

-- 2) dglv2: the skipped spot generators, as Orcs (creature 6)
INSERT INTO `creature_spawns` (`id`, `creature_id`, `map_id`, `point_x`, `point_y`, `range_x`, `range_y`, `range_width`, `range_height`, `spawn_limit`, `respawn_delay_ms`, `facing`, `active`) VALUES
	(260, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 183, 276, 162, 237, 43, 80, 5, 2000, -1, 1),
	(261, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 275, 203, 255, 181, 41, 45, 5, 2000, -1, 1),
	(262, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 419, 232, 391, 223, 58, 19, 5, 2000, -1, 1),
	(263, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 66, 371, 27, 322, 80, 100, 8, 2000, -1, 1),
	(264, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 289, 338, 257, 311, 66, 55, 8, 2000, -1, 1),
	(265, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 381, 149, 323, 79, 118, 141, 8, 2000, -1, 1),
	(266, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 238, 252, 209, 230, 60, 46, 8, 2000, -1, 1),
	(267, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 197, 117, 177, 99, 42, 38, 8, 2000, -1, 1),
	(268, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 238, 251, 228, 226, 21, 51, 8, 2000, -1, 1),
	(269, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 79, 457, 26, 445, 107, 25, 8, 2000, -1, 1),
	(270, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 252, 157, 229, 130, 48, 55, 8, 2000, -1, 1),
	(271, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 147, 210, 84, 199, 128, 24, 8, 2000, -1, 1),
	(272, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 315, 301, 291, 282, 49, 40, 8, 2000, -1, 1),
	(273, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 246, 31, 210, 20, 73, 23, 8, 2000, -1, 1),
	(274, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 419, 399, 369, 375, 102, 49, 8, 2000, -1, 1),
	(275, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 133, 159, 114, 138, 40, 43, 8, 2000, -1, 1),
	(276, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 200, 433, 162, 416, 78, 35, 8, 2000, -1, 1),
	(277, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 387, 141, 359, 116, 57, 52, 8, 2000, -1, 1),
	(278, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 256, 321, 221, 307, 72, 29, 8, 2000, -1, 1),
	(279, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 94, 94, 38, 60, 114, 69, 8, 2000, -1, 1),
	(280, 6, (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 103, 264, 85, 257, 37, 16, 8, 2000, -1, 1)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `creature_id` = new.`creature_id`, `map_id` = new.`map_id`, `point_x` = new.`point_x`, `point_y` = new.`point_y`, `range_x` = new.`range_x`, `range_y` = new.`range_y`, `range_width` = new.`range_width`, `range_height` = new.`range_height`, `spawn_limit` = new.`spawn_limit`, `respawn_delay_ms` = new.`respawn_delay_ms`, `facing` = new.`facing`, `active` = new.`active`;

-- 3) the inner barracks rooms: the 1999 second spot, 50 Attack-Dummy (creature 8), same rectangle as the first (57,32 to 110,110)
INSERT INTO `creature_spawns` (`id`, `creature_id`, `map_id`, `point_x`, `point_y`, `range_x`, `range_y`, `range_width`, `range_height`, `spawn_limit`, `respawn_delay_ms`, `facing`, `active`) VALUES
	(281, 8, (SELECT `id` FROM `maps` WHERE `internal_name` = 'arebrk21'), 84, 72, 57, 32, 54, 79, 50, 2000, -1, 1),
	(282, 8, (SELECT `id` FROM `maps` WHERE `internal_name` = 'arebrk22'), 84, 72, 57, 32, 54, 79, 50, 2000, -1, 1),
	(283, 8, (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvbrk21'), 84, 72, 57, 32, 54, 79, 50, 2000, -1, 1),
	(284, 8, (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvbrk22'), 84, 72, 57, 32, 54, 79, 50, 2000, -1, 1)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `creature_id` = new.`creature_id`, `map_id` = new.`map_id`, `point_x` = new.`point_x`, `point_y` = new.`point_y`, `range_x` = new.`range_x`, `range_y` = new.`range_y`, `range_width` = new.`range_width`, `range_height` = new.`range_height`, `spawn_limit` = new.`spawn_limit`, `respawn_delay_ms` = new.`respawn_delay_ms`, `facing` = new.`facing`, `active` = new.`active`;
