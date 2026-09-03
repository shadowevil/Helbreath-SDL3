-- release: 0.0.1-alpha
-- gamedata.db schema v1: live spawned creature/NPC instances - the world's runtime population.
-- Unlike the original Helbreath, creature state PERSISTS across reboots and long offline periods:
-- the world server loads this table at boot and resumes the population (a damaged creature stays
-- damaged; a dead one respawns once respawn_at passes), rather than respawning everything fresh.
-- If the table/db is missing it is rebuilt from world.db creature_spawns (gamedata stays the
-- regenerable cache/override layer over the static definitions).
--
-- guid is a durable id that survives restarts AND doubles as the entity's wire/streaming id; it is
-- allocated in a creature-only range so it never collides with player or static-object ids. map is
-- stored by internal_name (gamedata.db cannot foreign-key across to world.db). Rolled-once stats
-- (max_hp/max_mp/defense) live here so a reload restores the exact instance; per-attack rolls
-- (damage/crit) and experience are taken from the creatures template at the time of use.
CREATE TABLE spawned_creatures (
	guid INTEGER PRIMARY KEY,
	spawn_id INTEGER NOT NULL,
	creature_id INTEGER NOT NULL,
	map TEXT NOT NULL COLLATE NOCASE,
	x INTEGER NOT NULL,
	y INTEGER NOT NULL,
	direction INTEGER NOT NULL,
	max_hp INTEGER NOT NULL,
	current_hp INTEGER NOT NULL,
	max_mp INTEGER NOT NULL DEFAULT 0,
	current_mp INTEGER NOT NULL DEFAULT 0,
	defense INTEGER NOT NULL DEFAULT 0,
	ai_state INTEGER NOT NULL DEFAULT 0,
	target_guid INTEGER NOT NULL DEFAULT 0,
	dead INTEGER NOT NULL DEFAULT 0,
	respawn_at INTEGER NOT NULL DEFAULT 0,
	last_damaged_at INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX idx_spawned_creatures_map ON spawned_creatures(map);
