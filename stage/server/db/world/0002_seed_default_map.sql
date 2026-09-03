-- release: 0.0.1-alpha
-- world.db schema v2: seed the first converted map.
-- 'default' (the central wilderness) is registered active. Its initial spawn point
-- (134, 37) comes from the original default.txt (initial-point = 1 134 37); direction 4
-- is south (the entity default facing). The spawn point's map id is resolved by name so
-- this stays correct regardless of the row id 'default' received.
INSERT INTO maps (internal_name, active) VALUES ('default', 1);

INSERT INTO map_spawn_points (map_id, point_index, x, y, direction)
	SELECT id, 1, 134, 37, 4 FROM maps WHERE internal_name = 'default';
