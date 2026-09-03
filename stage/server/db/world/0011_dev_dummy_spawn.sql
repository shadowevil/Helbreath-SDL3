-- release: 0.0.1-alpha
-- world.db schema v11: a stationary, harmless training Dummy a few tiles from the 'default' map's initial
-- spawn point (134,37), so melee / dash / critical can be practiced right after entering the world. The
-- Dummy creature is non-aggressive, deals no damage and has 20-90 HP; the seed pins it (wander 0) so it
-- holds its tile. The spawn rectangle [135-141, 34-40] excludes the initial spawn tile, so the dummy never
-- lands on the player. Resolved at apply time, so it is a no-op if the 'default' map or the Dummy creature
-- is absent. One fast-respawning instance (~1s, so the practice target returns quickly after a kill). Dev/
-- testing content - remove or relocate when combat tuning is done.
INSERT INTO creature_spawns
	(creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)
	SELECT c.id, m.id, 138, 37, 135, 34, 7, 7, 1, 1000, 4, 1
	FROM maps m, creatures c
	WHERE m.internal_name = 'default' AND c.display_name = 'Dummy'
	ORDER BY c.id LIMIT 1;
