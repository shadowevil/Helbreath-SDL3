-- release: 0.0.1-alpha
-- world.db schema v4: static world objects (the "gameobjects" plane).
-- Each row is ONE placed object at a tile, identified by a SINGLE stable store id
-- (object_id) - exactly like a map tile carries a single tile_id. That id addresses the
-- runtime object pak (objects.pak) by arithmetic (object_sheet_cell_of); the original
-- sprite band id + frame that minted it die in the converter and never reach runtime.
-- The world server loads a map's rows at boot and streams the id to clients in range; the
-- client draws by the id alone (no registry, no pak traversal). A tile may carry several
-- objects (decals stack), so there is no uniqueness constraint on position.
CREATE TABLE gameobjects (
	id INTEGER PRIMARY KEY,
	object_id INTEGER NOT NULL,
	map TEXT NOT NULL COLLATE NOCASE,
	x_pos INTEGER NOT NULL,
	y_pos INTEGER NOT NULL
);
CREATE INDEX idx_gameobjects_map ON gameobjects(map);
