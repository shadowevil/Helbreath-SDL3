-- release: 0.0.1-alpha
-- world.db schema v10: real per-map creature spawns, translated from the original HGServer
-- MAPDATA by gen_creature_spawns_seed.ps1 (do not hand-edit; re-run the generator). Simple
-- spawns from spot-mob-generator; multi (random-mob) spawns + their weighted member pools
-- below. Each row resolves its creature(s) + map at apply time, so unknown types/maps insert
-- nothing.

INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 1, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_name = 'Skeleton' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 1, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Skeleton' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 1) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 1, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Zombie' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 1) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 1, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Stone-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 1) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 1, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Clay-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 1) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 1, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Scorpion' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 1) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 2, c.id, m.id, 126, 124, 112, 110, 28, 28, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 3 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 3, c.id, m.id, 126, 124, 112, 110, 28, 28, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 18 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 4, c.id, m.id, 56, 165, 38, 157, 36, 17, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 7 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 5, c.id, m.id, 56, 93, 45, 85, 22, 16, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 7 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 6, c.id, m.id, 91, 204, 81, 198, 20, 13, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 7, c.id, m.id, 160, 59, 152, 51, 16, 17, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 8, c.id, m.id, 55, 48, 47, 38, 17, 20, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 4 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 9, c.id, m.id, 177, 190, 167, 179, 19, 22, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 4 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 10, c.id, m.id, 205, 115, 192, 107, 26, 16, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 13 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 11, c.id, m.id, 206, 154, 192, 144, 27, 19, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 2 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 12, c.id, m.id, 125, 73, 109, 63, 33, 21, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 8 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 13, c.id, m.id, 138, 202, 126, 193, 25, 18, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = '2ndmiddle' AND c.display_id = 8 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 14, c.id, m.id, 106, 38, 74, 23, 65, 30, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'abaddon' AND c.display_id = 42 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 15, c.id, m.id, 58, 131, 30, 115, 57, 32, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'abaddon' AND c.display_id = 42 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 16, c.id, m.id, 157, 94, 141, 68, 33, 51, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'abaddon' AND c.display_id = 42 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 17, c.id, m.id, 46, 95, 23, 71, 46, 47, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'abaddon' AND c.display_id = 41 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 18, c.id, m.id, 148, 59, 120, 43, 55, 31, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'abaddon' AND c.display_id = 41 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 19, c.id, m.id, 153, 129, 127, 113, 52, 33, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'abaddon' AND c.display_id = 41 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 20, c.id, m.id, 64, 61, 34, 45, 61, 31, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'abaddon' AND c.display_id = 60 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 21, c.id, m.id, 105, 152, 75, 134, 59, 37, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'abaddon' AND c.display_id = 61 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 22, c.id, m.id, 107, 88, 71, 64, 73, 49, 40, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'abaddon' AND c.display_id = 62 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 23, c.id, m.id, 107, 88, 71, 64, 73, 49, 40, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'abaddon' AND c.display_id = 63 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 24, c.id, m.id, 107, 88, 71, 64, 73, 49, 40, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'abaddon' AND c.display_id = 66 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 25, c.id, m.id, 84, 72, 57, 32, 54, 79, 60, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arebrk11' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 26, c.id, m.id, 84, 72, 57, 32, 54, 79, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arebrk11' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 27, c.id, m.id, 84, 72, 57, 32, 54, 79, 60, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arebrk12' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 28, c.id, m.id, 84, 72, 57, 32, 54, 79, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arebrk12' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 29, c.id, m.id, 84, 72, 57, 32, 54, 79, 30, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arebrk21' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 30, c.id, m.id, 84, 72, 57, 32, 54, 79, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arebrk21' AND c.display_id = 25 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 31, c.id, m.id, 84, 72, 57, 32, 54, 79, 30, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arebrk22' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 32, c.id, m.id, 84, 72, 57, 32, 54, 79, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arebrk22' AND c.display_id = 25 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 33, c.id, m.id, 128, 92, 116, 80, 23, 23, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arefarm' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 34, c.id, m.id, 205, 111, 193, 102, 25, 18, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arefarm' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 35, c.id, m.id, 132, 47, 68, 22, 128, 50, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arefarm' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 36, c.id, m.id, 75, 194, 65, 173, 20, 42, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arefarm' AND c.display_id = 7 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 37, c.id, m.id, 151, 209, 137, 203, 27, 13, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arefarm' AND c.display_id = 7 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 38, c.id, m.id, 164, 102, 146, 88, 37, 29, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arefarm' AND c.display_id = 6 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 39, c.id, m.id, 96, 163, 84, 149, 25, 27, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arefarm' AND c.display_id = 6 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 40, c.id, m.id, 166, 36, 146, 26, 39, 21, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arefarm' AND c.display_id = 6 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 41, c.id, m.id, 212, 66, 206, 56, 13, 21, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arefarm' AND c.display_id = 12 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 42, c.id, m.id, 183, 209, 173, 199, 21, 19, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arefarm' AND c.display_id = 12 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 43, c.id, m.id, 203, 98, 185, 80, 36, 36, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arefarm' AND c.display_id = 2 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 44, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_name = 'Slime' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 44, c.id, 30 FROM creatures c
	WHERE c.display_name = 'Slime' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 44) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 44, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Giant-Ant' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 44) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 44, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Rabbit' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 44) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 44, c.id, 10 FROM creatures c
	WHERE c.display_name = 'Cat' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 44) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 44, c.id, 10 FROM creatures c
	WHERE c.display_name = 'Orc' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 44) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 45, c.id, m.id, 115, 49, 106, 43, 18, 13, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 46, c.id, m.id, 47, 175, 33, 167, 28, 17, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 47, c.id, m.id, 37, 195, 25, 187, 24, 17, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 48, c.id, m.id, 140, 244, 132, 235, 17, 18, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 49, c.id, m.id, 254, 200, 243, 191, 22, 18, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 50, c.id, m.id, 186, 242, 176, 233, 21, 18, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 12 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 51, c.id, m.id, 215, 237, 199, 225, 31, 25, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 12 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 52, c.id, m.id, 103, 39, 88, 31, 30, 16, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 7 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 53, c.id, m.id, 141, 50, 135, 44, 12, 12, 2, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 14 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 54, c.id, m.id, 69, 127, 63, 121, 12, 11, 2, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 14 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 55, c.id, m.id, 171, 146, 165, 140, 12, 12, 2, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 14 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 56, c.id, m.id, 141, 206, 135, 201, 11, 10, 2, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 14 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 57, c.id, m.id, 117, 246, 111, 241, 11, 10, 2, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 14 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 58, c.id, m.id, 154, 136, 142, 127, 25, 18, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 57 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 59, c.id, m.id, 127, 172, 116, 166, 22, 12, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 58 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 60, c.id, m.id, 107, 187, 96, 181, 22, 13, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 59 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 61, c.id, m.id, 162, 201, 150, 195, 23, 12, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresden' AND c.display_id = 57 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 62, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'aresdend1' AND c.display_name = 'Orc' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 62, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Orc' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 62) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 62, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Zombie' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 62) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 62, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Scorpion' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 62) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 62, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Amphis' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 62) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 62, c.id, 10 FROM creatures c
	WHERE c.display_name = 'Giant-Ant' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 62) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 63, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'areuni' AND c.display_name = 'Orc-Mage' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 63, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Orc-Mage' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 63) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 63, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Amphis' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 63) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 63, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Troll' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 63) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 63, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Cannibal-Plant' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 63) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 63, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Cyclops' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 63) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 64, c.id, m.id, 66, 38, 66, 38, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'arewrhus' AND c.display_name = 'Howard' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 65, c.id, m.id, 49, 33, 49, 33, 1, 1, 1, 30000, 5, 1
	FROM maps m, creatures c WHERE m.internal_name = 'bsmith_1' AND c.display_name = 'Tom' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 66, c.id, m.id, 49, 33, 49, 33, 1, 1, 1, 30000, 5, 1
	FROM maps m, creatures c WHERE m.internal_name = 'bsmith_1f' AND c.display_name = 'Tom' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 67, c.id, m.id, 49, 33, 49, 33, 1, 1, 1, 30000, 5, 1
	FROM maps m, creatures c WHERE m.internal_name = 'bsmith_2' AND c.display_name = 'Tom' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 68, c.id, m.id, 49, 33, 49, 33, 1, 1, 1, 30000, 5, 1
	FROM maps m, creatures c WHERE m.internal_name = 'bsmith_2f' AND c.display_name = 'Tom' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 69, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'btfield' AND c.display_name = 'Giant-Lizard' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 69, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Giant-Lizard' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 69) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 69, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Centaurus' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 69) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 69, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Ettin' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 69) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 69, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Tentocle' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 69) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 69, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Beholder' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 69) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 69, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Gagoyle' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 69) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 70, c.id, m.id, 45, 43, 45, 43, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'cityhall_1' AND c.display_name = 'William' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 71, c.id, m.id, 45, 43, 45, 43, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'cityhall_2' AND c.display_name = 'William' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 72, c.id, m.id, 57, 50, 57, 50, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'cmdhall_1' AND c.display_name = 'Gail' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 73, c.id, m.id, 57, 50, 57, 50, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'cmdhall_2' AND c.display_name = 'Gail' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 74, c.id, m.id, 82, 73, 81, 72, 2, 2, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'default' AND c.display_name = 'Guard-Neutral' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 75, c.id, m.id, 130, 75, 129, 74, 2, 2, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'default' AND c.display_name = 'Guard-Neutral' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 76, c.id, m.id, 105, 84, 100, 80, 10, 8, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'default' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 77, c.id, m.id, 113, 123, 105, 119, 15, 9, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'default' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 78, c.id, m.id, 124, 121, 118, 114, 13, 14, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'default' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 79, c.id, m.id, 92, 93, 86, 89, 12, 8, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'default' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 80, c.id, m.id, 67, 90, 61, 86, 11, 8, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'default' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 81, c.id, m.id, 72, 98, 68, 94, 9, 9, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'default' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 82, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_name = 'Zombie' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 82, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Zombie' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 82) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 82, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Skeleton' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 82) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 82, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Stone-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 82) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 82, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Clay-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 82) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 82, c.id, 10 FROM creatures c
	WHERE c.display_name = 'Orc-Mage' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 82) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 83, c.id, m.id, 372, 343, 348, 329, 49, 29, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 3 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 84, c.id, m.id, 180, 39, 159, 21, 42, 35, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 3 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 85, c.id, m.id, 108, 385, 82, 361, 51, 47, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 3 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 86, c.id, m.id, 445, 451, 427, 437, 36, 28, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 2 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 87, c.id, m.id, 59, 54, 37, 30, 44, 48, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 2 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 88, c.id, m.id, 55, 282, 21, 270, 67, 24, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 2 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 89, c.id, m.id, 341, 52, 323, 32, 35, 41, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 2 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 90, c.id, m.id, 51, 190, 33, 178, 36, 24, 8, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 91, c.id, m.id, 246, 93, 222, 75, 48, 37, 8, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 92, c.id, m.id, 154, 404, 144, 384, 19, 41, 8, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 93, c.id, m.id, 421, 352, 415, 321, 13, 62, 8, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 94, c.id, m.id, 43, 211, 33, 187, 21, 49, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 4 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 95, c.id, m.id, 212, 463, 190, 450, 43, 26, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 4 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 96, c.id, m.id, 112, 438, 86, 418, 53, 40, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 4 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 97, c.id, m.id, 443, 272, 412, 262, 62, 21, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv2' AND c.display_id = 4 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 98, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv3' AND c.display_name = 'Skeleton' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 98, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Skeleton' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 98) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 98, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Clay-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 98) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 98, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Orge' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 98) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 98, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Hellbound' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 98) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 98, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Troll' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 98) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 99, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv4' AND c.display_name = 'Skeleton' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 99, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Skeleton' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 99) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 99, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Stone-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 99) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 99, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Orge' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 99) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 99, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Hellbound' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 99) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 99, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Liche' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 99) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 100, c.id, m.id, 200, 200, 180, 180, 41, 41, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv4' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 101, c.id, m.id, 190, 190, 70, 70, 241, 241, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv4' AND c.display_id = 21 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 102, c.id, m.id, 200, 200, 170, 170, 61, 61, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'dglv4' AND c.display_id = 21 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 103, c.id, m.id, 41, 82, 27, 55, 28, 54, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'druncncity' AND c.display_id = 72 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 104, c.id, m.id, 154, 51, 140, 28, 28, 46, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'druncncity' AND c.display_id = 72 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 105, c.id, m.id, 42, 36, 29, 24, 26, 25, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'druncncity' AND c.display_id = 41 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 106, c.id, m.id, 162, 151, 152, 138, 21, 26, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'druncncity' AND c.display_id = 41 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 107, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'druncncity' AND c.display_name = 'Claw-Turtle' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 107, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Claw-Turtle' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 107) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 107, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Nizie' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 107) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 107, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Giant-Crayfish' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 107) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 107, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Stalker' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 107) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 107, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Giant-Frog' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 107) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 108, c.id, m.id, 84, 72, 57, 32, 54, 79, 60, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvbrk11' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 109, c.id, m.id, 84, 72, 57, 32, 54, 79, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvbrk11' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 110, c.id, m.id, 84, 72, 57, 32, 54, 79, 60, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvbrk12' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 111, c.id, m.id, 84, 72, 57, 32, 54, 79, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvbrk12' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 112, c.id, m.id, 84, 72, 57, 32, 54, 79, 30, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvbrk21' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 113, c.id, m.id, 84, 72, 57, 32, 54, 79, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvbrk21' AND c.display_id = 25 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 114, c.id, m.id, 84, 72, 57, 32, 54, 79, 30, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvbrk22' AND c.display_id = 24 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 115, c.id, m.id, 84, 72, 57, 32, 54, 79, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvbrk22' AND c.display_id = 25 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 116, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvfarm' AND c.display_name = 'Slime' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 116, c.id, 30 FROM creatures c
	WHERE c.display_name = 'Slime' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 116) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 116, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Giant-Ant' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 116) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 116, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Rabbit' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 116) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 116, c.id, 10 FROM creatures c
	WHERE c.display_name = 'Cat' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 116) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 116, c.id, 10 FROM creatures c
	WHERE c.display_name = 'Orc' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 116) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 117, c.id, m.id, 138, 131, 130, 115, 17, 31, 30, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvfarm' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 118, c.id, m.id, 144, 73, 124, 39, 39, 67, 30, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvfarm' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 119, c.id, m.id, 139, 208, 124, 201, 30, 14, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvfarm' AND c.display_id = 7 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 120, c.id, m.id, 178, 203, 164, 195, 28, 15, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvfarm' AND c.display_id = 7 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 121, c.id, m.id, 208, 101, 198, 90, 19, 22, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvfarm' AND c.display_id = 7 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 122, c.id, m.id, 57, 168, 43, 158, 27, 21, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvfarm' AND c.display_id = 6 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 123, c.id, m.id, 175, 60, 165, 43, 21, 34, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvfarm' AND c.display_id = 6 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 124, c.id, m.id, 121, 91, 111, 81, 21, 21, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvfarm' AND c.display_id = 6 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 125, c.id, m.id, 219, 211, 211, 194, 17, 34, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvfarm' AND c.display_id = 12 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 126, c.id, m.id, 85, 44, 71, 34, 27, 20, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvfarm' AND c.display_id = 12 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 127, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_name = 'Slime' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 127, c.id, 30 FROM creatures c
	WHERE c.display_name = 'Slime' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 127) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 127, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Giant-Ant' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 127) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 127, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Rabbit' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 127) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 127, c.id, 10 FROM creatures c
	WHERE c.display_name = 'Cat' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 127) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 127, c.id, 10 FROM creatures c
	WHERE c.display_name = 'Orc' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 127) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 128, c.id, m.id, 157, 36, 147, 30, 20, 13, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 129, c.id, m.id, 134, 248, 126, 236, 17, 24, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 130, c.id, m.id, 48, 64, 36, 56, 24, 16, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 131, c.id, m.id, 261, 183, 252, 174, 18, 18, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 132, c.id, m.id, 243, 217, 227, 210, 31, 14, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 0 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 133, c.id, m.id, 48, 186, 34, 176, 28, 21, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 12 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 134, c.id, m.id, 54, 215, 42, 205, 25, 20, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 12 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 135, c.id, m.id, 130, 35, 120, 27, 20, 17, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 7 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 136, c.id, m.id, 159, 58, 153, 52, 12, 12, 2, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_name = 'Guard-Elvine' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 137, c.id, m.id, 111, 90, 105, 84, 12, 12, 2, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_name = 'Guard-Elvine' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 138, c.id, m.id, 171, 146, 165, 140, 12, 12, 2, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_name = 'Guard-Elvine' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 139, c.id, m.id, 243, 130, 237, 124, 12, 12, 2, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_name = 'Guard-Elvine' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 140, c.id, m.id, 159, 250, 153, 244, 11, 12, 2, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_name = 'Guard-Elvine' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 141, c.id, m.id, 159, 141, 142, 131, 34, 19, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 57 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 142, c.id, m.id, 228, 156, 216, 148, 25, 16, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 58 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 143, c.id, m.id, 203, 127, 192, 121, 22, 13, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 59 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 144, c.id, m.id, 234, 111, 222, 105, 23, 13, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvine' AND c.display_id = 57 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 145, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvined1' AND c.display_name = 'Orc' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 145, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Orc' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 145) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 145, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Zombie' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 145) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 145, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Scorpion' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 145) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 145, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Amphis' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 145) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 145, c.id, 10 FROM creatures c
	WHERE c.display_name = 'Giant-Ant' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 145) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 146, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvuni' AND c.display_name = 'Orc-Mage' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 146, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Orc-Mage' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 146) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 146, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Amphis' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 146) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 146, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Troll' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 146) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 146, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Cannibal-Plant' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 146) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 146, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Cyclops' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 146) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 147, c.id, m.id, 66, 38, 66, 38, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'elvwrhus' AND c.display_name = 'Howard' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 148, c.id, m.id, 42, 44, 42, 44, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'gldhall_1' AND c.display_name = 'Kennedy' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 149, c.id, m.id, 42, 44, 42, 44, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'gldhall_2' AND c.display_name = 'Kennedy' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 150, c.id, m.id, 59, 42, 59, 42, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'gshop_1' AND c.display_name = 'ShopKeeper-W' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 151, c.id, m.id, 59, 42, 59, 42, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'gshop_1f' AND c.display_name = 'ShopKeeper-W' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 152, c.id, m.id, 59, 42, 59, 42, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'gshop_2' AND c.display_name = 'ShopKeeper-W' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 153, c.id, m.id, 59, 42, 59, 42, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'gshop_2f' AND c.display_name = 'ShopKeeper-W' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 154, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'huntzone1' AND c.display_name = 'Skeleton' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 154, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Skeleton' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 154) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 154, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Scorpion' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 154) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 154, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Amphis' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 154) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 154, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Zombie' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 154) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 154, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Stone-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 154) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 155, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'huntzone2' AND c.display_name = 'Skeleton' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 155, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Skeleton' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 155) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 155, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Scorpion' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 155) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 155, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Amphis' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 155) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 155, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Zombie' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 155) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 155, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Stone-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 155) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 156, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'huntzone3' AND c.display_name = 'Skeleton' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 156, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Skeleton' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 156) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 156, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Orc-Mage' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 156) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 156, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Cyclops' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 156) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 156, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Troll' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 156) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 156, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Stone-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 156) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 157, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'huntzone4' AND c.display_name = 'Skeleton' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 157, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Skeleton' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 157) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 157, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Orc-Mage' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 157) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 157, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Cyclops' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 157) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 157, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Troll' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 157) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 157, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Stone-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 157) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 158, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_name = 'Dark-Elf' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 158, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Dark-Elf' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 158) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 158, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Ice-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 158) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 158, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Beholder' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 158) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 158, c.id, 15 FROM creatures c
	WHERE c.display_name = 'DireBoar' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 158) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 158, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Frost' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 158) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 159, c.id, m.id, 55, 41, 28, 23, 54, 37, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 3 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 160, c.id, m.id, 79, 111, 51, 85, 55, 52, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 20 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 161, c.id, m.id, 247, 87, 225, 63, 45, 47, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 20 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 162, c.id, m.id, 179, 125, 159, 79, 39, 93, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 20 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 163, c.id, m.id, 168, 139, 137, 113, 62, 52, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 44 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 164, c.id, m.id, 209, 85, 179, 67, 59, 37, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 44 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 165, c.id, m.id, 65, 218, 45, 202, 39, 32, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 44 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 166, c.id, m.id, 239, 152, 215, 137, 48, 30, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 167, c.id, m.id, 137, 251, 108, 240, 58, 22, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 168, c.id, m.id, 53, 200, 35, 165, 37, 70, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 169, c.id, m.id, 206, 55, 174, 26, 63, 58, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 43 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 170, c.id, m.id, 134, 249, 102, 219, 63, 59, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 43 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 171, c.id, m.id, 203, 239, 179, 217, 48, 44, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 45 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 172, c.id, m.id, 109, 162, 89, 148, 39, 29, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 45 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 173, c.id, m.id, 221, 188, 198, 170, 46, 37, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 2 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 174, c.id, m.id, 68, 105, 50, 72, 37, 66, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 2 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 175, c.id, m.id, 124, 76, 94, 54, 59, 45, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'icebound' AND c.display_id = 2 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 176, c.id, m.id, 44, 33, 22, 21, 43, 24, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniaa' AND c.display_id = 8 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 177, c.id, m.id, 100, 38, 74, 23, 52, 30, 80, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniaa' AND c.display_id = 3 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 178, c.id, m.id, 67, 60, 31, 42, 72, 37, 40, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniaa' AND c.display_id = 63 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 179, c.id, m.id, 49, 103, 24, 82, 50, 42, 40, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniaa' AND c.display_id = 63 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 180, c.id, m.id, 94, 76, 58, 60, 72, 32, 100, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniaa' AND c.display_id = 62 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 181, c.id, m.id, 114, 75, 100, 57, 27, 35, 60, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniaa' AND c.display_id = 21 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 182, c.id, m.id, 111, 111, 93, 99, 35, 25, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniaa' AND c.display_id = 61 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 183, c.id, m.id, 36, 40, 22, 20, 28, 41, 50, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniab' AND c.display_id = 8 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 184, c.id, m.id, 93, 56, 69, 38, 47, 36, 80, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniab' AND c.display_id = 3 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 185, c.id, m.id, 84, 34, 40, 20, 89, 27, 40, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniab' AND c.display_id = 63 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 186, c.id, m.id, 56, 110, 24, 92, 63, 35, 40, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniab' AND c.display_id = 20 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 187, c.id, m.id, 54, 68, 22, 48, 63, 41, 100, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniab' AND c.display_id = 62 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 188, c.id, m.id, 106, 78, 86, 54, 40, 49, 60, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniab' AND c.display_id = 21 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 189, c.id, m.id, 56, 111, 36, 101, 39, 19, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'inferniab' AND c.display_id = 61 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 190, c.id, m.id, 100, 66, 30, 39, 140, 54, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'maze' AND c.display_id = 45 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 191, c.id, m.id, 103, 114, 75, 94, 57, 39, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'maze' AND c.display_id = 64 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 192, c.id, m.id, 46, 162, 24, 147, 45, 30, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'maze' AND c.display_id = 66 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 193, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'maze' AND c.display_name = 'Claw-Turtle' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 193, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Claw-Turtle' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 193) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 193, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Gagoyle' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 193) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 193, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Dark-Elf' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 193) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 193, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Beholder' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 193) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 193, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Tentocle' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 193) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 194, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middled1n' AND c.display_name = 'Zombie' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 194, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Zombie' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 194) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 194, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Skeleton' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 194) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 194, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Stone-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 194) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 194, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Clay-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 194) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 194, c.id, 10 FROM creatures c
	WHERE c.display_name = 'Amphis' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 194) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 195, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middled1x' AND c.display_name = 'Zombie' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 195, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Zombie' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 195) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 195, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Skeleton' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 195) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 195, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Stone-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 195) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 195, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Clay-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 195) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 195, c.id, 10 FROM creatures c
	WHERE c.display_name = 'Orc-Mage' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 195) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 196, c.id, m.id, 77, 395, 53, 380, 49, 30, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 19 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 197, c.id, m.id, 437, 335, 419, 315, 35, 39, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 19 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 198, c.id, m.id, 68, 77, 34, 69, 67, 15, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 19 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 199, c.id, m.id, 434, 215, 397, 194, 74, 42, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 19 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 200, c.id, m.id, 108, 465, 92, 451, 31, 28, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 8 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 201, c.id, m.id, 329, 54, 317, 38, 23, 33, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 8 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 202, c.id, m.id, 386, 403, 360, 391, 52, 24, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 7 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 203, c.id, m.id, 245, 264, 79, 114, 333, 301, 3, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 7 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 204, c.id, m.id, 280, 313, 268, 301, 25, 23, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 12 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 205, c.id, m.id, 222, 190, 214, 182, 17, 15, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 12 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 206, c.id, m.id, 221, 189, 213, 181, 17, 15, 5, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 12 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 207, c.id, m.id, 187, 383, 169, 373, 35, 21, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 208, c.id, m.id, 69, 169, 49, 159, 39, 20, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 1 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 209, c.id, m.id, 227, 111, 205, 93, 45, 35, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 4 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 210, c.id, m.id, 305, 295, 287, 286, 36, 18, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 4 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 211, c.id, m.id, 451, 384, 437, 374, 27, 20, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 4 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 212, c.id, m.id, 435, 160, 424, 152, 22, 15, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 4 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 213, c.id, m.id, 292, 222, 284, 216, 17, 13, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 6 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 214, c.id, m.id, 191, 270, 181, 266, 19, 9, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 6 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 215, c.id, m.id, 87, 289, 80, 285, 14, 7, 20, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 6 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 216, c.id, m.id, 339, 348, 285, 242, 109, 211, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 48 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 217, c.id, m.id, 382, 125, 354, 108, 55, 34, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 23 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 218, c.id, m.id, 85, 380, 34, 350, 102, 61, 18, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 3 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 219, c.id, m.id, 287, 182, 269, 156, 35, 53, 18, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 3 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 220, c.id, m.id, 251, 251, 1, 1, 500, 500, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 41 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 221, c.id, m.id, 251, 251, 1, 1, 500, 500, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 41 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 222, c.id, m.id, 281, 112, 255, 92, 52, 41, 10, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 48 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 223, c.id, m.id, 293, 441, 266, 420, 54, 42, 15, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 23 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 224, c.id, m.id, 263, 254, 107, 202, 312, 103, 40, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 38 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 225, c.id, m.id, 251, 251, 1, 1, 500, 500, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 42 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 226, c.id, m.id, 428, 307, 420, 293, 16, 28, 3, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 21 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 227, c.id, m.id, 185, 228, 143, 208, 83, 41, 6, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'middleland' AND c.display_id = 49 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 228, c.id, m.id, 123, 34, 24, 20, 198, 29, 60, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'procella' AND c.display_id = 38 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 229, c.id, m.id, 130, 214, 30, 202, 199, 25, 40, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'procella' AND c.display_id = 38 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 230, c.id, m.id, 76, 104, 44, 82, 64, 43, 60, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'procella' AND c.display_id = 71 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 231, c.id, m.id, 143, 187, 109, 169, 67, 37, 80, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'procella' AND c.display_id = 71 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 232, c.id, m.id, 196, 69, 179, 29, 34, 81, 80, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'procella' AND c.display_id = 70 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 233, c.id, m.id, 71, 168, 43, 126, 57, 84, 80, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'procella' AND c.display_id = 70 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 234, c.id, m.id, 181, 139, 149, 115, 64, 47, 60, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'procella' AND c.display_id = 50 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 235, c.id, m.id, 77, 121, 29, 49, 95, 145, 60, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'procella' AND c.display_id = 64 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 236, c.id, m.id, 177, 120, 133, 49, 89, 142, 60, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'procella' AND c.display_id = 66 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 237, c.id, m.id, 175, 121, 173, 76, 5, 90, 80, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'procella' AND c.display_id = 65 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 238, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh1' AND c.display_name = 'Clay-Golem' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 238, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Clay-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 238) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 238, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Orge' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 238) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 238, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Hellbound' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 238) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 238, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Dark-Elf' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 238) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 238, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Beholder' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 238) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 239, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh2' AND c.display_name = 'Dark-Elf' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 239, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Dark-Elf' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 239) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 239, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Ice-Golem' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 239) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 239, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Beholder' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 239) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 239, c.id, 15 FROM creatures c
	WHERE c.display_name = 'DireBoar' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 239) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 239, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Frost' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 239) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 240, c.id, 1, m.id, 128, 128, 15, 15, 210, 210, 25, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_name = 'Dark-Elf' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 240, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Dark-Elf' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 240) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 240, c.id, 25 FROM creatures c
	WHERE c.display_name = 'Beholder' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 240) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 240, c.id, 20 FROM creatures c
	WHERE c.display_name = 'Hellbound' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 240) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 240, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Gagoyle' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 240) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)
	SELECT 240, c.id, 15 FROM creatures c
	WHERE c.display_name = 'Liche' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = 240) ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 241, c.id, m.id, 88, 201, 82, 195, 13, 11, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 46 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 242, c.id, m.id, 88, 201, 82, 195, 13, 11, 2, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 43 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 243, c.id, m.id, 88, 201, 82, 195, 13, 11, 3, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 45 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 244, c.id, m.id, 88, 201, 82, 195, 13, 11, 8, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 44 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 245, c.id, m.id, 41, 271, 35, 265, 11, 11, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 46 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 246, c.id, m.id, 41, 271, 35, 265, 11, 11, 6, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 43 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 247, c.id, m.id, 41, 271, 35, 265, 11, 11, 6, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 45 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 248, c.id, m.id, 41, 271, 35, 265, 11, 11, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 44 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 249, c.id, m.id, 231, 253, 225, 248, 11, 10, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 46 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 250, c.id, m.id, 231, 253, 225, 248, 11, 10, 8, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 43 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 251, c.id, m.id, 231, 253, 225, 248, 11, 10, 4, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 45 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)
	SELECT 252, c.id, m.id, 231, 253, 225, 248, 11, 10, 1, 2000, 1
	FROM maps m, creatures c WHERE m.internal_name = 'toh3' AND c.display_id = 44 ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 253, c.id, m.id, 66, 38, 66, 38, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'wrhus_1' AND c.display_name = 'Howard' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 254, c.id, m.id, 66, 38, 66, 38, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'wrhus_1f' AND c.display_name = 'Howard' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 255, c.id, m.id, 66, 38, 66, 38, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'wrhus_2' AND c.display_name = 'Howard' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 256, c.id, m.id, 66, 38, 66, 38, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'wrhus_2f' AND c.display_name = 'Howard' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 257, c.id, m.id, 49, 33, 49, 33, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'wzdtwr_1' AND c.display_name = 'Gandlf' ORDER BY c.id LIMIT 1;
INSERT INTO creature_spawns
	(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT 258, c.id, m.id, 49, 33, 49, 33, 1, 1, 1, 30000, 4, 1
	FROM maps m, creatures c WHERE m.internal_name = 'wzdtwr_2' AND c.display_name = 'Gandlf' ORDER BY c.id LIMIT 1;
