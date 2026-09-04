-- release: 0.0.2-alpha
-- world.db schema v46: place the five rebuilt buildings v45 held back, which makes the re-minted
-- object id space fully dense.
--
-- WHY THIS EXISTS. v45 placed 58 of the 86 rebuilt whole-building instances and deliberately left
-- five display_ids unplaced: 1014 (obj242-243-244), 1018 (obj376-377), 1022 (obj384-385), 1023
-- (obj386-387) and 1026 (obj425). The art for all five has been in the object store since that
-- same archive pass, pivots and all - only the placements were missing. This adds the 28 rows that
-- were held back. With them every one of the 17 rebuilt building cells is placed and the id space
-- 1..1030 becomes fully dense for the first time: 1025 distinct placed ids -> 1030.
--
-- WHY THEY WERE HELD BACK. Their cutouts are LARGER than the object strips they replace, so the
-- instance size derived from the old slices did not agree with the art, and a wrong size is a
-- wrong anchor. obj425 is the clearest case: a 640x832 cutout against a 640x380 derived footprint,
-- the width exact and the height 2.2x. The likely explanation is that these five carry lower-storey
-- art that used to live in the TILE layer, which would make them tile+object buildings of the same
-- kind as obj422, obj427 and obj428. That hypothesis changes nothing about what this plane stores -
-- an id, a map and a tile - so it does not block placing them; it only means the anchor may sit a
-- few tiles off once the building is drawn.
--
-- SO THESE ANCHORS ARE PROVISIONAL. They come from the collision footprint, the same derivation
-- the other 58 used, with two falling back to the art rectangle where no collision data survived.
-- Unlike the other 58 they have NOT been confirmed against the drawn building. The decision was to
-- place them now and nudge the offsets by eye afterwards, so a future reader should treat these 28
-- coordinates as a starting point rather than as a derived-and-confirmed result.
--
-- ONE THING WORTH KNOWING ABOUT THE DATA. Eight of the 28 rows are co-located pairs: 1022 carries
-- 12 rows over 6 distinct tiles and 1023 carries 4 over 2, each of those instances appearing twice
-- at the identical tile. They are the first exact duplicates in a plane that had none across its
-- 50778 rows, and they most likely come from the derivation counting once per source strip instead
-- of once per instance. They go in as contracted rather than being quietly de-duplicated, because
-- dropping rows on a guess is worse than carrying a flagged one: the schema has allowed stacked
-- objects since v4, so nothing breaks, and if the pairs turn out to be an artefact a later
-- migration removes them by name.
--
-- WHAT CHANGES. INSERT, and nothing else. No delete, no update, no renumber - every one of the
-- 50778 rows already in the plane is left exactly as it stands, and the count walks 50778 -> 50806.
-- The new rows land on four maps: aresden 12, elvine 12, arefarm 2, elvfarm 2.
--
-- AND IT CHECKS ITSELF, the same way v45 did. The guard table's only meaningful column is a SIGNED
-- deviation constrained to zero, so a short insert aborts exactly as loudly as a long one. The
-- runner wraps a migration file in a single transaction, so a failed CHECK rolls the whole file
-- back and the server refuses to start rather than running on a half-placed world. The counts are
-- written as absolute numbers on purpose: this plane is seeded and edited only by the migration
-- chain, so its size at v45 is a fact about the chain and not about one particular database.
--
-- The five ids carry ZERO placements before this file runs, and that is asserted below. It is what
-- lets every "after" count be attributed: anything sitting on 1014, 1018, 1022, 1023 or 1026 when
-- this migration finishes was put there by this migration.

CREATE TABLE gameobjects_placement_guard (
	stage     TEXT NOT NULL,
	deviation INTEGER NOT NULL CHECK (deviation = 0)
);

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'before: the plane is the 50778 rows v45 left', count(*) - 50778
	FROM gameobjects;

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'before: every placement sits in the v45 id space 1..1030', count(*)
	FROM gameobjects
	WHERE object_id < 1 OR object_id > 1030;

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'before: 1025 of the 1030 store cells are placed', count(DISTINCT object_id) - 1025
	FROM gameobjects;

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'before: the five held-back ids carry no placements at all', count(*)
	FROM gameobjects
	WHERE object_id IN (1014, 1018, 1022, 1023, 1026);

-- The held-back placements. One row per building INSTANCE, keyed by the object's anchor tile.
-- "collision" means the anchor came from the building's collision footprint, "art-rect fallback"
-- from the art rectangle where no collision data survived; both are provenance for a reader, not
-- columns - the id, the map and the tile are all the plane stores.
INSERT INTO gameobjects (object_id, map, x_pos, y_pos) VALUES
	-- aresden: 12 placements
	-- 1014  obj242-243-244  (2)
	(1014, 'aresden',  95, 161),		-- collision
	(1014, 'aresden',  86, 144),		-- art-rect fallback
	-- 1018  obj376-377  (3)
	(1018, 'aresden', 250, 107),		-- collision
	(1018, 'aresden',  44,  94),		-- collision
	(1018, 'aresden', 270, 106),		-- art-rect fallback
	-- 1022  obj384-385  (4, collision) - 2 tiles, each carrying a co-located pair
	(1022, 'aresden', 221, 128), (1022, 'aresden', 221, 128),
	(1022, 'aresden', 106, 178), (1022, 'aresden', 106, 178),
	-- 1023  obj386-387  (2, collision) - 1 tile carrying a co-located pair
	(1023, 'aresden',  49, 112), (1023, 'aresden',  49, 112),
	-- 1026  obj425  (1, collision)
	(1026, 'aresden', 116,  90),

	-- elvine: 12 placements
	-- 1014  obj242-243-244  (2, collision)
	(1014, 'elvine', 214,  89), (1014, 'elvine', 195,  72),
	-- 1018  obj376-377  (3, collision)
	(1018, 'elvine', 249, 162), (1018, 'elvine', 179, 221), (1018, 'elvine', 185, 172),
	-- 1022  obj384-385  (4, collision) - 2 tiles, each carrying a co-located pair
	(1022, 'elvine',  91, 170), (1022, 'elvine',  91, 170),
	(1022, 'elvine', 201, 123), (1022, 'elvine', 201, 123),
	-- 1023  obj386-387  (2, collision) - 1 tile carrying a co-located pair
	(1023, 'elvine', 174,  71), (1023, 'elvine', 174,  71),
	-- 1026  obj425  (1, collision)
	(1026, 'elvine',  80, 134),

	-- arefarm: 2 placements
	-- 1022  obj384-385  (2, collision) - 1 tile carrying a co-located pair
	(1022, 'arefarm',  38,  84), (1022, 'arefarm',  38,  84),

	-- elvfarm: 2 placements
	-- 1022  obj384-385  (2, collision) - 1 tile carrying a co-located pair
	(1022, 'elvfarm',  70, 191), (1022, 'elvfarm',  70, 191);

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: the plane is 50806 rows', count(*) - 50806
	FROM gameobjects;

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: 28 held-back placements landed', count(*) - 28
	FROM gameobjects
	WHERE object_id IN (1014, 1018, 1022, 1023, 1026);

-- Per-id counts, because a total of 28 could still be 28 rows spread the wrong way.
INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: 1014 obj242-243-244 takes 4', count(*) - 4
	FROM gameobjects WHERE object_id = 1014;

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: 1018 obj376-377 takes 6', count(*) - 6
	FROM gameobjects WHERE object_id = 1018;

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: 1022 obj384-385 takes 12', count(*) - 12
	FROM gameobjects WHERE object_id = 1022;

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: 1023 obj386-387 takes 4', count(*) - 4
	FROM gameobjects WHERE object_id = 1023;

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: 1026 obj425 takes 2', count(*) - 2
	FROM gameobjects WHERE object_id = 1026;

-- And the same 28 counted the other way, by map.
INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: aresden takes 12 of them', count(*) - 12
	FROM gameobjects
	WHERE object_id IN (1014, 1018, 1022, 1023, 1026) AND map = 'aresden';

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: elvine takes 12 of them', count(*) - 12
	FROM gameobjects
	WHERE object_id IN (1014, 1018, 1022, 1023, 1026) AND map = 'elvine';

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: arefarm takes 2 of them', count(*) - 2
	FROM gameobjects
	WHERE object_id IN (1014, 1018, 1022, 1023, 1026) AND map = 'arefarm';

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: elvfarm takes 2 of them', count(*) - 2
	FROM gameobjects
	WHERE object_id IN (1014, 1018, 1022, 1023, 1026) AND map = 'elvfarm';

-- The maps table lives in this same database, so this one really can be checked here rather than
-- left to the server: a placement naming a map that does not exist would simply never draw.
INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: every new placement names a map that exists', count(*)
	FROM gameobjects
	WHERE object_id IN (1014, 1018, 1022, 1023, 1026)
	  AND map NOT IN (SELECT internal_name FROM maps);

-- The point of the whole exercise: the id space is dense. Every cell the store holds is placed
-- somewhere, so no rebuilt building is sitting in the archive with nowhere to appear.
INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: all 1030 store cells are placed', count(DISTINCT object_id) - 1030
	FROM gameobjects;

INSERT INTO gameobjects_placement_guard (stage, deviation)
	SELECT 'after: nothing sits outside the 1..1030 id space', count(*)
	FROM gameobjects
	WHERE object_id < 1 OR object_id > 1030;

-- Every guard held, so the scaffolding goes. The migration is its own record.
DROP TABLE gameobjects_placement_guard;
