-- release: 0.2.0-alpha
-- content sha256: a656c4377ca0bed4dcbd744cfa51df431235a7e77974ae9c58d7daaeb5f856be
-- content sha256 (name form): 4d63b642eb6e82063a321218711b5184653ff4167c0e92f53f14ab8c118e8fda
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0416 (user rulings 2026-10-08, middleland): 0030 gave middleland a ceiling of 1000 and left it at 377 fixed creatures with no random
-- rule (1999 had none), 37.7% of the ceiling. The band rule is "50% is the target", so middleland is brought to 500 = 50% of 1000:
-- 1) The seven thinnest fixed kinds each gain 10 on the map total, split evenly across that kind's spawners on middleland (the remainder
--    to the lowest spawner id). Catapults are unchanged. The fixed total goes 377 -> 447:
--      mountain_giant 25 -> 35 (216: 15 -> 20, 222: 10 -> 15)   werewolf 25 -> 35 (217: 10 -> 15, 223: 15 -> 20)
--      amphis 15 -> 25 (204: 5 -> 9, 205: 5 -> 8, 206: 5 -> 8)   ettin 6 -> 16 (227)   scorpion 4 -> 14 (202: 1 -> 6, 203: 3 -> 8)
--      demon 3 -> 13 (226)   gargoyle 1 -> 11 (225)
-- 2) A random rule, which 1999 never gave this map: cap 53 (500 - 447; the cap counts followers too), respawn_delay_ms and
--    min_player_distance_tiles take their defaults (2000, 7). Members, by weight (integers, ratio 3 x 50 : 2 x 25 = 75% : 25%):
--    zombie 50, skeleton 50, orc_mage 50 (new to the map) share 75%; cyclops 25, werewolf 25 share 25%. Followers are the kind's own
--    counts in every other rule, which are the 1999 `MobGenerator` counts (`Game.cpp:26627`): zombie, skeleton and orc_mage 0-2,
--    cyclops 0-1. Werewolf is in no rule and in no 1999 random level, so it takes cyclops's 0-1 (the same tier of heavy mob).
--    Member ids 131-135 (0030 ends at 130).
-- `default` is the user's explicit exception to the 50% band: it stays at its 51 fixed spawns with no random rule.
-- Idempotent: absolute values and merges, so a second run changes nothing.

-- 1) fixed spawners (by spawner id; the creature mix and the catapults are unchanged)
UPDATE `creature_spawns` SET `spawn_limit` = 20 WHERE `id` = 216;
UPDATE `creature_spawns` SET `spawn_limit` = 15 WHERE `id` = 222;
UPDATE `creature_spawns` SET `spawn_limit` = 15 WHERE `id` = 217;
UPDATE `creature_spawns` SET `spawn_limit` = 20 WHERE `id` = 223;
UPDATE `creature_spawns` SET `spawn_limit` = 9 WHERE `id` = 204;
UPDATE `creature_spawns` SET `spawn_limit` = 8 WHERE `id` = 205;
UPDATE `creature_spawns` SET `spawn_limit` = 8 WHERE `id` = 206;
UPDATE `creature_spawns` SET `spawn_limit` = 16 WHERE `id` = 227;
UPDATE `creature_spawns` SET `spawn_limit` = 6 WHERE `id` = 202;
UPDATE `creature_spawns` SET `spawn_limit` = 8 WHERE `id` = 203;
UPDATE `creature_spawns` SET `spawn_limit` = 13 WHERE `id` = 226;
UPDATE `creature_spawns` SET `spawn_limit` = 11 WHERE `id` = 225;

-- 2) middleland's random rule and its members
INSERT INTO `map_random_spawn_rules` (`map_id`, `spawn_limit`, `respawn_delay_ms`, `min_player_distance_tiles`) VALUES
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'middleland'), 53, 2000, 7)
AS new ON DUPLICATE KEY UPDATE `spawn_limit` = new.`spawn_limit`, `respawn_delay_ms` = new.`respawn_delay_ms`, `min_player_distance_tiles` = new.`min_player_distance_tiles`;
INSERT INTO `map_random_spawn_members` (`id`, `map_id`, `creature_id`, `weight`, `followers_min`, `followers_max`) VALUES
	(131, (SELECT `id` FROM `maps` WHERE `internal_name` = 'middleland'), 9, 50, 0, 2),
	(132, (SELECT `id` FROM `maps` WHERE `internal_name` = 'middleland'), 11, 50, 0, 2),
	(133, (SELECT `id` FROM `maps` WHERE `internal_name` = 'middleland'), 12, 50, 0, 2),
	(134, (SELECT `id` FROM `maps` WHERE `internal_name` = 'middleland'), 19, 25, 0, 1),
	(135, (SELECT `id` FROM `maps` WHERE `internal_name` = 'middleland'), 31, 25, 0, 1)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `map_id` = new.`map_id`, `creature_id` = new.`creature_id`, `weight` = new.`weight`, `followers_min` = new.`followers_min`, `followers_max` = new.`followers_max`;
