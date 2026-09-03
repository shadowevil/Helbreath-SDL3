-- release: 0.0.1-alpha
-- gamedata.db schema v3: live ground items - items lying on the world's tiles, waiting to be picked up.
-- Transient runtime world state (like spawned_creatures): the world server loads this at boot and resumes
-- the items. Unlike creatures, ground items are NOT regenerable from world.db (a drop is player-created,
-- not authored), so a wiped gamedata.db simply loses any items on the ground - acceptable for transient
-- drops. Each item carries its own despawn time, so a long-down server drops nothing back that has expired.
--
-- ground_instance_id is a durable id that survives restarts AND doubles as the entity's wire/streaming id;
-- it is allocated in a ground-item-only range so it never collides with player, creature, or object ids.
-- map is stored by internal_name (gamedata.db cannot foreign-key across to world.db). item_id points at
-- world.db items(id) - a CROSS-DATABASE reference, so it is NOT a foreign key (validated at load like
-- player_items.item_id; an unknown id is dropped from the world, logged).
--
-- A tile holds a STACK of items, ordered by z (the per-tile layer). The top of a tile's stack is the
-- highest z; the client renders ONLY the top item per tile and a pickup always takes the top. A new drop
-- gets z = (max z on that tile) + 1. The per-tile count is capped (worldserver.json
-- ground_items_per_tile_max); a drop onto a full tile is rejected, never silently destroyed.
--
-- owner_id is the OWNING character id (0 = nobody / free-for-all). owner_protect_until is a UTC epoch ms:
-- before it, only owner_id may pick the item up; after it, anyone may (the loot head-start, used by both
-- player drops and future NPC loot). despawn_at is dropped_at + the configured lifetime; a tick sweep
-- removes items past it. usage_count (per-instance charges remaining for partly-used items) is deferred to
-- the effects-system migration, which adds it here AND on player_items together.
CREATE TABLE ground_items (
	ground_instance_id  INTEGER PRIMARY KEY,
	item_id             INTEGER NOT NULL,                 -- world.db items(id); cross-db, validated at load (no FK)
	map                 TEXT NOT NULL COLLATE NOCASE,     -- internal_name
	x                   INTEGER NOT NULL,
	y                   INTEGER NOT NULL,
	z                   INTEGER NOT NULL DEFAULT 0,        -- per-tile stack layer; top = highest z
	quantity            INTEGER NOT NULL DEFAULT 1,
	owner_id            INTEGER NOT NULL DEFAULT 0,        -- owning character id; 0 = nobody / free-for-all
	dropped_at          INTEGER NOT NULL,                  -- UTC epoch ms
	despawn_at          INTEGER NOT NULL,                  -- UTC epoch ms (dropped_at + lifetime)
	owner_protect_until INTEGER NOT NULL DEFAULT 0          -- UTC epoch ms; before this only owner_id may pick up
);
CREATE INDEX idx_ground_items_map ON ground_items(map);
