-- release: 0.0.1-alpha
-- world.db schema v6: per-map teleport tiles (server-authoritative warps).
-- Each row links a SOURCE tile on one map to a DESTINATION on another (or the same) map. When a
-- player steps onto a source tile the server checks requirements (none yet) and, if allowed, warps
-- the player to the destination. dest_x/dest_y of -1 means "use the destination map's initial spawn
-- point" (the same sentinel spawns use). The link data comes from the original per-map server config
-- (teleport-loc lines), not the .map; per-teleport requirements are a future addition (extra columns).
CREATE TABLE map_teleports (
	id INTEGER PRIMARY KEY,
	source_map TEXT NOT NULL COLLATE NOCASE,
	source_x INTEGER NOT NULL,
	source_y INTEGER NOT NULL,
	dest_map TEXT NOT NULL COLLATE NOCASE,
	dest_x INTEGER NOT NULL,
	dest_y INTEGER NOT NULL
);
CREATE INDEX idx_map_teleports_source ON map_teleports(source_map);
