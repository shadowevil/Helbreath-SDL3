-- release: 0.2.0-alpha
-- content sha256: 01568d39bec5736609882ff3ccdef64a7e1c36498451662191f53b0441351377
-- content sha256 (name form): 5fb30c4e1081a0a85b9879e50b6181ff79ce2793d96d31a3b5a45e360e4b1e67
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0416 (user rulings 2026-10-08, "curve C" and the band rule): every map's creature ceiling follows its WALKABLE AREA, not the
-- 1999 `maximum-object`, and every population is brought into the band: "50% is the target, 75% is the limit".
--   w       = walkable tiles of the compiled map: terrain tiles that are neither blocked nor water (the measure the model used).
--   density = tiles per creature: w < 15000: 70 - 15 * (15000 - w) / 15000;  15000..40000: 70;  w > 40000: 70 + 60 * min(1, (w - 40000) / 40000).
--   target  = round(w / density) (half up);  limit = clamp(ceil(target / 0.75), 100, 1000).
--   total   = the fixed spawners' caps plus the map's random cap (0029's, which counts followers).
-- 1) `map_creature_limits`: a row for EVERY map (79; 0029 had 61). The 18 maps with no creature now state theirs, so none leans on the
--    server's default 1000. Limits may rise or fall (the curve decides). The 100 floor is so a tiny map never hits its own cap.
-- 2) Random caps (`map_random_spawn_rules.spawn_limit`), per map:
--    total < 50% of the limit  -> the random cap rises so total = ceil(0.50 * limit), where the map has a random rule or 1999 gave it a
--      live `random-mob-generator`: 2ndmiddle 180 -> 210, arefarm 50 -> 186, aresden 58 -> 224, elvfarm 55 -> 174, elvine 58 -> 224,
--      icebound 205 -> 221, maze 15 -> 66, toh2 150 -> 250, toh3 93 -> 208 (towns and farms follow the same rule as every map).
--    50%..80%                  -> left as is.
--    total > 80%               -> random is cut so total = round(0.75 * limit): btfield 675 -> 591, dglv2 503 -> 363, huntzone1 263 -> 237,
--      huntzone3 263 -> 188, huntzone4 263 -> 245.
--    Maps with no generator in 1999 and no rule get none (default, middleland, the jails, shops, halls, warehouses, the empty maps).
-- 3) druncncity gets its random rule back (0027 dropped it): 1999 `druncncity.txt` has `random-mob-generator = 1 18`, and `Game.cpp`
--    level 18 rolls Tentocle 1%, Claw-Turtle 10%, Nizie 38%, Giant-Crayfish 30%, Stalker 10%, Giant-Frog 11%; followers are the 1999
--    per-kind counts (Claw-Turtle and Giant-Frog 0-2, Tentocle / Giant-Crayfish / Stalker 1, Nizie 0). Cap 91 (total 191 = 50% of 382),
--    respawn_delay_ms and min_player_distance_tiles take their defaults (2000, 7), member ids 125-130.
-- 4) Fixed spawners are cut only where the fixed total alone passes 80% (no random exists there): inferniaa 380 -> 137, inferniab
--    380 -> 140, procella 660 -> 524 = round(0.75 * limit), every spawner scaled in proportion (largest remainder, each at least 1,
--    creature mix kept). No spawner is added or removed.
-- Idempotent: absolute values and merges, so a second run changes nothing.

-- 1) the map creature ceiling, every map
INSERT INTO `map_creature_limits` (`map_id`, `creature_limit`) VALUES
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'default'), 202),
	((SELECT `id` FROM `maps` WHERE `internal_name` = '2ndmiddle'), 659),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'abaddon'), 352),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arebrk11'), 126),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arebrk12'), 134),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arebrk21'), 134),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arebrk22'), 135),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arefarm'), 672),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arejail'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'aresden'), 796),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'aresdend1'), 208),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'areuni'), 364),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'arewrhus'), 135),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'bisle'), 660),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'bsmith_1'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'bsmith_1f'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'bsmith_2'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'bsmith_2f'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'btfield'), 788),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'cath_1'), 143),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'cath_2'), 143),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'cityhall_1'), 144),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'cityhall_2'), 144),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'cmdhall_1'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'cmdhall_2'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2'), 812),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv3'), 662),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv4'), 659),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'druncncity'), 382),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvbrk11'), 126),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvbrk12'), 134),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvbrk21'), 134),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvbrk22'), 135),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvfarm'), 678),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvine'), 795),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvined1'), 206),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvjail'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvuni'), 383),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'elvwrhus'), 135),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'fightzone1'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'fightzone2'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'fightzone3'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'fightzone4'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'fightzone5'), 111),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'fightzone6'), 107),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'fightzone7'), 108),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'fightzone8'), 120),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'fightzone9'), 100),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gldhall_1'), 146),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gldhall_2'), 146),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'godh'), 370),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gshop_1'), 104),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gshop_1f'), 104),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gshop_2'), 104),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'gshop_2f'), 104),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'hrampart'), 316),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone1'), 316),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone2'), 351),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone3'), 251),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone4'), 326),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'icebound'), 782),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'inferniaa'), 183),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'inferniab'), 186),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'maze'), 252),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'middled1n'), 224),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'middled1x'), 200),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'middleland'), 1000),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'procella'), 698),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'resurr1'), 111),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'resurr2'), 111),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'toh1'), 324),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'toh2'), 499),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'toh3'), 499),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wrhus_1'), 135),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wrhus_1f'), 135),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wrhus_2'), 135),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wrhus_2f'), 135),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wzdtwr_1'), 136),
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'wzdtwr_2'), 138)
AS new ON DUPLICATE KEY UPDATE `creature_limit` = new.`creature_limit`;

-- 2) random caps that rise or fall (new limit each)
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 210 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = '2ndmiddle');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 186 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'arefarm');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 224 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'aresden');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 591 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'btfield');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 363 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'dglv2');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 174 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvfarm');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 224 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'elvine');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 237 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone1');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 188 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone3');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 245 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'huntzone4');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 221 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'icebound');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 66 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'maze');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 250 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'toh2');
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 208 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'toh3');

-- 3) druncncity's random rule and its 1999 level 18 members
INSERT INTO `map_random_spawn_rules` (`map_id`, `spawn_limit`, `respawn_delay_ms`, `min_player_distance_tiles`) VALUES
	((SELECT `id` FROM `maps` WHERE `internal_name` = 'druncncity'), 91, 2000, 7)
AS new ON DUPLICATE KEY UPDATE `spawn_limit` = new.`spawn_limit`, `respawn_delay_ms` = new.`respawn_delay_ms`, `min_player_distance_tiles` = new.`min_player_distance_tiles`;
INSERT INTO `map_random_spawn_members` (`id`, `map_id`, `creature_id`, `weight`, `followers_min`, `followers_max`) VALUES
	(125, (SELECT `id` FROM `maps` WHERE `internal_name` = 'druncncity'), 26, 1, 1, 1),
	(126, (SELECT `id` FROM `maps` WHERE `internal_name` = 'druncncity'), 34, 10, 0, 2),
	(127, (SELECT `id` FROM `maps` WHERE `internal_name` = 'druncncity'), 44, 38, 0, 0),
	(128, (SELECT `id` FROM `maps` WHERE `internal_name` = 'druncncity'), 27, 30, 1, 1),
	(129, (SELECT `id` FROM `maps` WHERE `internal_name` = 'druncncity'), 30, 10, 1, 1),
	(130, (SELECT `id` FROM `maps` WHERE `internal_name` = 'druncncity'), 16, 11, 0, 2)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `map_id` = new.`map_id`, `creature_id` = new.`creature_id`, `weight` = new.`weight`, `followers_min` = new.`followers_min`, `followers_max` = new.`followers_max`;

-- 4) fixed spawners scaled down to the band (by spawner id; the creature mix is unchanged)
UPDATE `creature_spawns` SET `spawn_limit` = 18 WHERE `id` = 176;
UPDATE `creature_spawns` SET `spawn_limit` = 29 WHERE `id` = 177;
UPDATE `creature_spawns` SET `spawn_limit` = 14 WHERE `id` = 178;
UPDATE `creature_spawns` SET `spawn_limit` = 14 WHERE `id` = 179;
UPDATE `creature_spawns` SET `spawn_limit` = 36 WHERE `id` = 180;
UPDATE `creature_spawns` SET `spawn_limit` = 22 WHERE `id` = 181;
UPDATE `creature_spawns` SET `spawn_limit` = 4 WHERE `id` = 182;
UPDATE `creature_spawns` SET `spawn_limit` = 18 WHERE `id` = 183;
UPDATE `creature_spawns` SET `spawn_limit` = 29 WHERE `id` = 184;
UPDATE `creature_spawns` SET `spawn_limit` = 15 WHERE `id` = 185;
UPDATE `creature_spawns` SET `spawn_limit` = 15 WHERE `id` = 186;
UPDATE `creature_spawns` SET `spawn_limit` = 37 WHERE `id` = 187;
UPDATE `creature_spawns` SET `spawn_limit` = 22 WHERE `id` = 188;
UPDATE `creature_spawns` SET `spawn_limit` = 4 WHERE `id` = 189;
UPDATE `creature_spawns` SET `spawn_limit` = 48 WHERE `id` = 228;
UPDATE `creature_spawns` SET `spawn_limit` = 32 WHERE `id` = 229;
UPDATE `creature_spawns` SET `spawn_limit` = 48 WHERE `id` = 230;
UPDATE `creature_spawns` SET `spawn_limit` = 63 WHERE `id` = 231;
UPDATE `creature_spawns` SET `spawn_limit` = 63 WHERE `id` = 232;
UPDATE `creature_spawns` SET `spawn_limit` = 63 WHERE `id` = 233;
UPDATE `creature_spawns` SET `spawn_limit` = 48 WHERE `id` = 234;
UPDATE `creature_spawns` SET `spawn_limit` = 48 WHERE `id` = 235;
UPDATE `creature_spawns` SET `spawn_limit` = 48 WHERE `id` = 236;
UPDATE `creature_spawns` SET `spawn_limit` = 63 WHERE `id` = 237;
