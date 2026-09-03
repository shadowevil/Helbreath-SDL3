-- release: 0.0.1-alpha
-- world.db schema v8: creature / NPC definitions and their map spawns (developer-authored
-- static data). A "creatures" row is a gameplay TEMPLATE addressed by its own id; display_id
-- tells the client how it looks (the entity_registry handle -> sprites/entities/<name>.pak) and
-- is never the primary key, so several templates may reuse one art (a weak vs an elite orc). The
-- shared creature class supplies the generic behaviour; the numbers here drive it. Stats are
-- min/max ranges rolled with a strong RNG - per spawned INSTANCE for hp/mp/defense (fixed for the
-- creature's life, persisted in gamedata.spawned_creatures), per ATTACK for damage/crit, and at
-- death for experience. Fractions (crit chance/damage, regen percent) are REAL: crit chance is a
-- probability 0..1, crit damage a multiplier (2.0 = double), regen_percent a fraction of max per
-- tick. Times are milliseconds; ranges/distances are tiles. gold_min/max is the loot drop range.
-- wander_distance is the idle roam radius from the home tile; chase_distance is how far it will
-- pursue a target before leashing back home (wander <= chase). attack_range is how many tiles away it
-- can hit a target (1 = melee/adjacent, more = reach/ranged); the AI closes only to within this distance.
-- The seeded values are translated from the original HGServer NPC.cfg (see gen_creatures_seed.ps1).
CREATE TABLE creatures (
	id INTEGER PRIMARY KEY,
	display_id INTEGER NOT NULL,
	display_name TEXT NOT NULL,
	hp_min INTEGER NOT NULL,
	hp_max INTEGER NOT NULL,
	mp_min INTEGER NOT NULL DEFAULT 0,
	mp_max INTEGER NOT NULL DEFAULT 0,
	damage_min INTEGER NOT NULL DEFAULT 0,
	damage_max INTEGER NOT NULL DEFAULT 0,
	defense_min INTEGER NOT NULL DEFAULT 0,
	defense_max INTEGER NOT NULL DEFAULT 0,
	base_crit_chance REAL NOT NULL DEFAULT 0.0,
	base_crit_damage REAL NOT NULL DEFAULT 1.0,
	experience_min INTEGER NOT NULL DEFAULT 0,
	experience_max INTEGER NOT NULL DEFAULT 0,
	gold_min INTEGER NOT NULL DEFAULT 0,
	gold_max INTEGER NOT NULL DEFAULT 0,
	sight_range INTEGER NOT NULL DEFAULT 6,
	attack_range INTEGER NOT NULL DEFAULT 1,
	chase_distance INTEGER NOT NULL DEFAULT 12,
	wander_distance INTEGER NOT NULL DEFAULT 5,
	is_aggressive INTEGER NOT NULL DEFAULT 0,
	-- combat identity. faction: 1 = neutral creature, 2 = enemy creature, 3 = Aresden, 4 = Elvine (town
	-- guards) - used by the relationship/PvP rules. invulnerable: 1 = never targetable for damage (the
	-- shop/quest keepers); they can still be selected for interaction.
	faction INTEGER NOT NULL DEFAULT 1,
	invulnerable INTEGER NOT NULL DEFAULT 0,
	move_delay_ms INTEGER NOT NULL DEFAULT 500,
	attack_delay_ms INTEGER NOT NULL DEFAULT 1000,
	regen_time INTEGER NOT NULL DEFAULT 5000,
	regen_percent REAL NOT NULL DEFAULT 0.01,
	regen_tick INTEGER NOT NULL DEFAULT 1000
);

-- Where a creature spawns: an anchor point (its home, for leashing / chase_distance) plus a
-- spawn/roam rectangle (absolute map tiles) within which instances appear and wander, a
-- population cap and a respawn delay. The world server reads active rows at boot and maintains
-- the live population. map_id is a same-db FK to maps (the world.db standard); the live instances
-- (gamedata.db) reference the map by name instead, since SQLite cannot foreign-key across files.
-- multi_creature selects the spawner KIND: 0 = SIMPLE (every instance is creature_id); 1 = MULTI (each
-- instance's creature is rolled by weight from creature_spawn_members - the "random mob" zones). A multi
-- spawner still keeps a valid creature_id as a fallback (used if it somehow has no members).
CREATE TABLE creature_spawns (
	id INTEGER PRIMARY KEY,
	creature_id INTEGER NOT NULL REFERENCES creatures(id) ON DELETE CASCADE,
	multi_creature INTEGER NOT NULL DEFAULT 0,
	map_id INTEGER NOT NULL REFERENCES maps(id) ON DELETE CASCADE,
	point_x INTEGER NOT NULL,
	point_y INTEGER NOT NULL,
	range_x INTEGER NOT NULL DEFAULT 0,
	range_y INTEGER NOT NULL DEFAULT 0,
	range_width INTEGER NOT NULL DEFAULT 0,
	range_height INTEGER NOT NULL DEFAULT 0,
	spawn_limit INTEGER NOT NULL DEFAULT 1,
	respawn_delay_ms INTEGER NOT NULL DEFAULT 5000,
	-- fixed spawn facing (0-7 clockwise from north; 4 = south, 5 = south-west). -1 = random per instance
	-- (the monster default - a fresh group should not all stare one way). Named NPCs pin it to face a post.
	facing INTEGER NOT NULL DEFAULT -1,
	active INTEGER NOT NULL DEFAULT 1
);
CREATE INDEX idx_creature_spawns_map ON creature_spawns(map_id);

-- The weighted creature pool for a MULTI spawner (creature_spawns.multi_creature = 1). Each row is one
-- candidate creature with a relative weight; per spawned instance the server sums the spawner's member
-- weights and picks proportionally. Authored explicitly (data, not a runtime tier system) - a "random
-- mob" zone lists exactly the creatures that may appear in it, level-appropriate per the map. A SIMPLE
-- spawner has no members and always spawns its creature_id.
CREATE TABLE creature_spawn_members (
	id INTEGER PRIMARY KEY,
	spawn_id INTEGER NOT NULL REFERENCES creature_spawns(id) ON DELETE CASCADE,
	creature_id INTEGER NOT NULL REFERENCES creatures(id) ON DELETE CASCADE,
	weight INTEGER NOT NULL DEFAULT 1
);
CREATE INDEX idx_creature_spawn_members_spawn ON creature_spawn_members(spawn_id);
