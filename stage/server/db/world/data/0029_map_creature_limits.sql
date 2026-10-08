-- release: 0.2.0-alpha
-- content sha256: 4a5a01e1aaaa22a0901808470be318e30d5a2b2ad30ea549c2c8f12f34eb38f5
-- content sha256 (name form): 7b1a8ee3d99d76fd13fb4739225de0dd8987c339d148745d241521ec78de7e46
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0416 (user design 2026-10-08): three independent caps. Each fixed spawner keeps its own cap (`creature_spawns.spawn_limit`),
-- a map's random cap (`map_random_spawn_rules.spawn_limit`) counts random creatures and their followers only, and the new
-- `map_creature_limits.creature_limit` is a hard ceiling over everything that is not a player (fixed, random, followers, summons,
-- scripted spawns): a spawn that would pass it is refused. The fixed total and the random cap together sit at about 50-75% of the
-- ceiling, so random spawns top a map up and a summon still has room. This supersedes 0027's "maximum-object - 30 - fixed" random
-- caps (the `- 30` was 1999's own reserve, and 1999 counted all NPCs in one number).
--
-- 1) `map_creature_limits` (new table, key `map_id`, CASCADE on `maps`; the schema pass adds it on an ordinary boot): one row per map
--    that has any spawn (a fixed spawner or a random rule), 61 maps. creature_limit = the map's 1999 `maximum-object`
--    (`working/reference/original/Files/MAPDATA/<map>.txt`) capped at 1000; a map that file does not give one (the shop, hall and
--    warehouse interiors) takes the server's default, 1000, stated here so the row is visible and tunable.
-- 2) random caps, re-derived against that ceiling. Non-town maps: round(0.75 * ceiling) - the map's fixed total (floor 0), so a
--    random-only map holds 75% of its ceiling in random creatures. Towns and farms (aresden, elvine, arefarm, elvfarm): round(fixed / 3)
--    - random is about a quarter of the population, the rest fixed - clamped so fixed + random stays within 75% of the ceiling.
--    All 23 rules change (aresden/elvine 396 -> 58, elvfarm 105 -> 55, toh3 108 -> 93, the rest in the UPDATEs below).
--    Maps with NO rule stay without one (abaddon, default, druncncity, the barracks, inferniaa/b, middleland, procella):
--    their fixed total is the 1999 spot population, and `abaddon`, `default` and `druncncity` still sit at 100% of their ceiling
--    (the three shrinks 0027 made are an open user decision).
-- 3) arefarm gains the random rule 1999 had commented out (`arefarm.TXT:72`, `//random-mob-generator = 1 1`; elvfarm's own line is
--    live): limit 50, the level 1 members elvfarm already uses (slime 30, giant_ant 25, rabbit 25, cat 10, orc 10, weights; no
--    followers), ids 120-124. respawn_delay_ms and min_player_distance_tiles take their defaults (2000, 7).
-- Idempotent: absolute values and merges, so a second run changes nothing.

-- 1) the map creature ceiling
INSERT INTO `map_creature_limits` (`map_id`, `creature_limit`) VALUES
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'default'), 50),
	((SELECT `id` FROM `maps` WHERE `internal_name` = '2ndmiddle'), 400),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'abaddon'), 200),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arebrk11'), 200),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arebrk12'), 200),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arebrk21'), 200),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arebrk22'), 200),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arefarm'), 300),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'aresden'), 600),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'aresdend1'), 180),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'areuni'), 350),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arewrhus'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'bsmith_1'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'bsmith_1f'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'bsmith_2'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'bsmith_2f'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'btfield'), 900),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'cityhall_1'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'cityhall_2'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'cmdhall_1'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'cmdhall_2'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 999),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv3'), 700),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv4'), 600),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'druncncity'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvbrk11'), 200),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvbrk12'), 200),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvbrk21'), 200),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvbrk22'), 200),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvfarm'), 300),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvine'), 600),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvined1'), 180),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvuni'), 350),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvwrhus'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gldhall_1'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gldhall_2'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gshop_1'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gshop_1f'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gshop_2'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gshop_2f'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone1'), 350),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone2'), 350),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone3'), 350),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone4'), 350),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'icebound'), 500),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'inferniaa'), 400),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'inferniab'), 400),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'maze'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'middled1n'), 150),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'middled1x'), 150),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'middleland'), 750),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'procella'), 700),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'toh1'), 300),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'toh2'), 200),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'toh3'), 180),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wrhus_1'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wrhus_1f'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wrhus_2'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wrhus_2f'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wzdtwr_1'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wzdtwr_2'), 1000)
AS new ON DUPLICATE KEY UPDATE `creature_limit` = new.`creature_limit`;

-- 2) random caps (new limit each)
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 180 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = '2ndmiddle');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 58 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'aresden');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 135 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'aresdend1');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 263 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'areuni');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 675 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'btfield');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 503 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 525 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv3');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 345 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv4');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 55 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvfarm');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 58 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvine');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 135 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvined1');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 263 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvuni');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 263 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone1');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 263 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone2');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 263 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone3');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 263 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone4');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 205 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'icebound');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 15 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'maze');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 113 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'middled1n');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 113 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'middled1x');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 225 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'toh1');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 150 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'toh2');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 93 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'toh3');

-- 3) arefarm: the random rule and its members
INSERT INTO `map_random_spawn_rules` (`map_id`, `spawn_limit`, `respawn_delay_ms`, `min_player_distance_tiles`) VALUES
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arefarm'), 50, 2000, 7)
AS new ON DUPLICATE KEY UPDATE `spawn_limit` = new.`spawn_limit`, `respawn_delay_ms` = new.`respawn_delay_ms`, `min_player_distance_tiles` = new.`min_player_distance_tiles`;
INSERT INTO `map_random_spawn_members` (`id`, `map_id`, `creature_id`, `weight`, `followers_min`, `followers_max`) VALUES
	(120, (SELECT `id` FROM `maps` WHERE `internal_name` = 'arefarm'), 1, 30, 0, 0),
	(121, (SELECT `id` FROM `maps` WHERE `internal_name` = 'arefarm'), 4, 25, 0, 0),
	(122, (SELECT `id` FROM `maps` WHERE `internal_name` = 'arefarm'), 2, 25, 0, 0),
	(123, (SELECT `id` FROM `maps` WHERE `internal_name` = 'arefarm'), 3, 10, 0, 0),
	(124, (SELECT `id` FROM `maps` WHERE `internal_name` = 'arefarm'), 6, 10, 0, 0)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `map_id` = new.`map_id`, `creature_id` = new.`creature_id`, `weight` = new.`weight`, `followers_min` = new.`followers_min`, `followers_max` = new.`followers_max`;
