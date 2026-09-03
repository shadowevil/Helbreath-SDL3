-- release: 0.0.1-alpha
-- world.db schema v1: the map registry (developer-authored static definitions).
-- Every map is registered here with an on/off switch; the world server loads and admits
-- players only to active maps. Initial spawn points live in their own table keyed by map
-- id (a map may carry several indexed points, like the original). Map entry-requirement
-- data (level gates, etc.) is a later addition.
CREATE TABLE maps (
	id INTEGER PRIMARY KEY,
	internal_name TEXT NOT NULL UNIQUE COLLATE NOCASE,
	active INTEGER NOT NULL DEFAULT 1
);

CREATE TABLE map_spawn_points (
	id INTEGER PRIMARY KEY,
	map_id INTEGER NOT NULL REFERENCES maps(id) ON DELETE CASCADE,
	point_index INTEGER NOT NULL,
	x INTEGER NOT NULL,
	y INTEGER NOT NULL,
	direction INTEGER NOT NULL
);
CREATE INDEX idx_map_spawn_points_map ON map_spawn_points(map_id);
