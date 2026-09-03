-- release: 0.0.1-alpha
-- player.db schema v3: per-character world position (a sub-table off characters).
-- One row per character. map_name is the map's stable internal name (a player.db ->
-- world.db numeric reference cannot be enforced across separate databases, so the name
-- is stored). A freshly created character stores a sentinel position (x/y = -1) meaning
-- "use the map's initial point", which the world server resolves at entry.
CREATE TABLE character_position (
	character_id INTEGER PRIMARY KEY REFERENCES characters(id) ON DELETE CASCADE,
	map_name TEXT NOT NULL,
	x INTEGER NOT NULL,
	y INTEGER NOT NULL,
	direction INTEGER NOT NULL
);
