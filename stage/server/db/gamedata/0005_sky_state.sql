-- release: 0.0.1-alpha
-- The server-owned sky, persisted across restarts (and crashes, via the periodic checkpoint):
-- the single global day-night clock row plus one weather row per map (values are the sim's 0..1
-- levels and goals; map is TEXT because gamedata.db cannot reference world.db's maps table).
CREATE TABLE world_clock_state (
	id INTEGER PRIMARY KEY CHECK (id = 1),
	time01 REAL NOT NULL
);

CREATE TABLE sky_state (
	map TEXT PRIMARY KEY COLLATE NOCASE,
	clouds REAL NOT NULL,
	weather REAL NOT NULL,
	clouds_goal REAL NOT NULL,
	weather_goal REAL NOT NULL
);
