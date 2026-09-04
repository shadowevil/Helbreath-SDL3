-- release: 0.0.2-alpha
-- world.db schema v45: cull the last two sliced-building cells, re-point the survivors onto the
-- re-minted id space, and place the first rebuilt whole buildings.
--
-- WHY THIS EXISTS. v43 tore out the sliced town buildings - the 32x32 strips the 1999 converter
-- left behind because it had no notion of a multi-tile object - and v44 re-pointed the survivors
-- at the re-minted object store (1462 display_ids down to 1015). That cull missed two cells.
-- Display_ids 476 and 493 are both church / clock-tower spires cut from sprite obj225 (pak
-- Tile223-225); they were extracted and confirmed by eye, and they belong to buildings that are
-- being rebuilt whole, so they go the same way the other 447 did. In the SAME archive pass that
-- dropped them, the first 17 whole-building cutouts were APPENDED at display_ids 1014-1030. The
-- object store therefore went 1015 -> 1013 -> 1030, and was verified cell by cell against the
-- saved file, 1030 of 1030 pixel-exact.
--
-- So this migration is one archive pass expressed in the placement plane, and it has to do all
-- three parts together or the world points at the wrong art in between.
--
-- WHAT CHANGES, IN ORDER.
--   1. DELETE the 4 placements of old ids 476 and 493 (one per spire in each town).
--   2. RENUMBER every surviving placement, closing the two holes the cull left. A display_id
--      resolves to its art cell by arithmetic (sheet = (id - 1) / 256, frame = (id - 1) % 256),
--      so a hole cannot be skipped over - everything above it MOVED in the archive and has to
--      move here too. The map is three contiguous runs and nothing else:
--          old    1- 475 -> unchanged      (475 ids)
--          old  477- 492 -> shift -1       ( 16 ids, past the 476 hole)
--          old  494-1015 -> shift -2       (522 ids, past both holes)
--   3. INSERT the 58 rebuilt whole-building placements, all at display_ids 1014-1030.
--
-- The row count walks 50724 -> 50720 -> 50720 -> 50778, and the id space 1..1015 -> 1..1013 ->
-- 1..1030. The new rows land on four maps: aresden 24, elvine 28, arefarm 3, elvfarm 3.
--
-- WHY ONLY 12 OF THE 17 NEW IDS APPEAR. Five of the rebuilt buildings - 1014 (obj242-244), 1018
-- (obj376-377), 1022 (obj384-385), 1023 (obj386-387) and 1026 (obj425) - have no placements yet
-- because their instance sizes are still unresolved. Their absence is deliberate and expected;
-- the art exists in the store and the placements follow in a later migration.
--
-- HOW THE RENUMBER CANNOT COLLIDE. Ids only ever shift DOWNWARD, so a sequence of range
-- subtractions would risk a later statement catching a row an earlier one had already moved.
-- The whole old -> new mapping is materialised first, into a table this migration never writes
-- to again, and applied by ONE update: each placement is visited exactly once and reads its new
-- id from a static table, so nothing can shift twice and visit order cannot matter. This is the
-- same technique v44 used, for the same reason.
--
-- AND IT CHECKS ITSELF. old_id PRIMARY KEY rejects a duplicated source id; new_id UNIQUE rejects
-- two old ids collapsing onto one, which is injectivity enforced rather than argued. The guard
-- table's CHECK aborts on any deviation from the counts above, and the runner wraps a migration
-- file in a single transaction, so an abort rolls the whole thing back and the server refuses to
-- start rather than running on half-rebuilt data. The counts are asserted as absolute numbers on
-- purpose: this plane is seeded and edited only by the migration chain, so its size at v44 is a
-- fact about the chain, not about one particular database.

-- The assertion table. A CHECK that fails takes the whole migration down with it, which is the
-- point: a half-renumbered world is worse than one that will not start. Every row must be zero,
-- and a deviation is signed - a short count fails exactly as a long one does.
CREATE TABLE gameobjects_rebuild_guard (
	stage     TEXT NOT NULL,
	deviation INTEGER NOT NULL CHECK (deviation = 0)
);

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'before: the plane is the 50724 rows v43 left', count(*) - 50724
	FROM gameobjects;

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'before: every placement sits in the v44 id space 1..1015', count(*)
	FROM gameobjects
	WHERE object_id < 1 OR object_id > 1015;

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'before: the two missed spires carry exactly 4 placements', count(*) - 4
	FROM gameobjects
	WHERE object_id IN (476, 493);

-- Stage 1: the two spire cells that v43 missed. The four rows are written out here because after
-- this statement they exist nowhere else - and the ids themselves are about to stop meaning what
-- they mean, so "476" alone would not identify them again.
--     476  aresden 189, 80      476  elvine 135, 64
--     493  aresden 150,108      493  elvine 150,112
DELETE FROM gameobjects
WHERE object_id IN (476, 493);		-- obj225 spires, one placement per town each

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 1: the cull leaves 50720 rows', count(*) - 50720
	FROM gameobjects;

-- Stage 2: close the two holes. The mapping's domain is generated as the full old id space
-- 1..1015 rather than read back from the placements, so new_id UNIQUE proves the renumber
-- injective over every id the store could hold - not merely over the ids that happen to be
-- placed. The CASE is the three runs from the header, and nothing else.
CREATE TABLE gameobjects_id_remap (
	old_id INTEGER PRIMARY KEY,
	new_id INTEGER NOT NULL UNIQUE
);

WITH RECURSIVE old_ids(old_id) AS (
	SELECT 1
	UNION ALL
	SELECT old_id + 1 FROM old_ids WHERE old_id < 1015
)
INSERT INTO gameobjects_id_remap (old_id, new_id)
	SELECT old_id,
		CASE
			WHEN old_id <= 475 THEN old_id			-- below both holes
			WHEN old_id <= 492 THEN old_id - 1		-- past the 476 hole
			ELSE old_id - 2							-- past 476 and 493
		END
	FROM old_ids
	WHERE old_id NOT IN (476, 493);

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 2: the mapping covers all 1013 survivors', count(*) - 1013
	FROM gameobjects_id_remap;

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 2: no placement carries an id the mapping does not cover', count(*)
	FROM gameobjects
	WHERE object_id NOT IN (SELECT old_id FROM gameobjects_id_remap);

-- The one update. gameobjects_id_remap is read, never written, so every row's new value comes
-- from a mapping that does not move underneath the statement.
UPDATE gameobjects SET object_id =
	(SELECT new_id FROM gameobjects_id_remap WHERE old_id = gameobjects.object_id);

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 2: every placement landed in the new 1..1013 id space', count(*)
	FROM gameobjects
	WHERE object_id < 1 OR object_id > 1013;

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 2: the renumber moved rows, it did not lose any', count(*) - 50720
	FROM gameobjects;

-- Stage 3: the rebuilt buildings. One row per building INSTANCE now, where the sliced version
-- needed one row per 32x32 cell - which is why 58 rows replace the 2321 that came out. The
-- coordinate is the object's anchor tile, derived from the original slices: "collision" means it
-- came from the building's collision footprint, "art-rect fallback" from the art rectangle where
-- no collision data survived. Both are provenance, not columns; the id, map and tile are all the
-- plane stores.
INSERT INTO gameobjects (object_id, map, x_pos, y_pos) VALUES
	-- aresden: 24 placements
	-- 1015  obj370-371  (4, collision)
	(1015, 'aresden',  63,  80), (1015, 'aresden',  67, 153), (1015, 'aresden', 127, 191),
	(1015, 'aresden', 208,  60),
	-- 1016  obj372-373  (5, collision)
	(1016, 'aresden',  33, 128), (1016, 'aresden',  47,  84), (1016, 'aresden', 229,  69),
	(1016, 'aresden', 238, 117), (1016, 'aresden', 262, 139),
	-- 1017  obj374-375  (5, collision)
	(1017, 'aresden',  48, 140), (1017, 'aresden',  86, 191), (1017, 'aresden', 146, 178),
	(1017, 'aresden', 191, 206), (1017, 'aresden', 239, 150),
	-- 1019  obj378-379  (5, collision)
	(1019, 'aresden',  93,  74), (1019, 'aresden', 103, 206), (1019, 'aresden', 170, 215),
	(1019, 'aresden', 228,  95), (1019, 'aresden', 261, 168),
	-- 1020  obj380-381  (1, collision)
	(1020, 'aresden', 209, 108),
	-- 1021  obj382-383  (1, collision)
	(1021, 'aresden', 125, 162),
	-- 1025  obj422  (1, art-rect fallback)
	(1025, 'aresden', 137, 102),
	-- 1028  obj427  (1, collision)
	(1028, 'aresden', 172,  82),
	-- 1030  obj429  (1, collision)
	(1030, 'aresden', 161, 195),

	-- elvine: 28 placements
	-- 1015  obj370-371  (10, collision)
	(1015, 'elvine',  50, 114), (1015, 'elvine',  70, 168), (1015, 'elvine',  80,  65),
	(1015, 'elvine',  93, 102), (1015, 'elvine', 139,  51), (1015, 'elvine', 153, 222),
	(1015, 'elvine', 208, 160), (1015, 'elvine', 222, 130), (1015, 'elvine', 224, 170),
	(1015, 'elvine', 247,  94),
	-- 1016  obj372-373  (2)
	(1016, 'elvine',  63, 143),		-- collision
	(1016, 'elvine', 267, 163),		-- art-rect fallback
	-- 1017  obj374-375  (6, collision)
	(1017, 'elvine',  50, 155), (1017, 'elvine',  61,  93), (1017, 'elvine',  67,  53),
	(1017, 'elvine',  94,  47), (1017, 'elvine', 141, 174), (1017, 'elvine', 192, 242),
	-- 1019  obj378-379  (6, collision)
	(1019, 'elvine',  72, 110), (1019, 'elvine', 162, 187), (1019, 'elvine', 179, 258),
	(1019, 'elvine', 195,  72), (1019, 'elvine', 237, 181), (1019, 'elvine', 252, 125),
	-- 1021  obj382-383  (1, collision)
	(1021, 'elvine', 224, 148),
	-- 1024  obj422  (1, art-rect fallback)
	(1024, 'elvine', 137, 106),
	-- 1029  obj428  (1, collision)
	(1029, 'elvine', 118,  66),
	-- 1030  obj429  (1, collision)
	(1030, 'elvine', 233, 107),

	-- arefarm: 3 placements
	-- 1021  obj382-383  (1, collision)
	(1021, 'arefarm',  58,  65),
	-- 1027  obj426  (1, collision)
	(1027, 'arefarm',  46, 126),
	-- 1030  obj429  (1, collision)
	(1030, 'arefarm',  67,  87),

	-- elvfarm: 3 placements
	-- 1021  obj382-383  (1, collision)
	(1021, 'elvfarm',  87, 174),
	-- 1027  obj426  (1, collision)
	(1027, 'elvfarm',  88, 141),
	-- 1030  obj429  (1, collision)
	(1030, 'elvfarm', 115, 187);

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 3: the plane is 50778 rows', count(*) - 50778
	FROM gameobjects;

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 3: 58 whole-building placements landed', count(*) - 58
	FROM gameobjects
	WHERE object_id > 1013;

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 3: nothing sits outside the new 1..1030 id space', count(*)
	FROM gameobjects
	WHERE object_id < 1 OR object_id > 1030;

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 3: aresden takes 24 of them', count(*) - 24
	FROM gameobjects
	WHERE object_id > 1013 AND map = 'aresden';

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 3: elvine takes 28 of them', count(*) - 28
	FROM gameobjects
	WHERE object_id > 1013 AND map = 'elvine';

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 3: arefarm takes 3 of them', count(*) - 3
	FROM gameobjects
	WHERE object_id > 1013 AND map = 'arefarm';

INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 3: elvfarm takes 3 of them', count(*) - 3
	FROM gameobjects
	WHERE object_id > 1013 AND map = 'elvfarm';

-- The maps table lives in this same database, so this one really can be checked here rather than
-- left to the server: a new placement naming a map that does not exist would simply never draw.
INSERT INTO gameobjects_rebuild_guard (stage, deviation)
	SELECT 'stage 3: every new placement names a map that exists', count(*)
	FROM gameobjects
	WHERE object_id > 1013 AND map NOT IN (SELECT internal_name FROM maps);

-- Every guard held, so the scaffolding goes. The migration is its own record.
DROP TABLE gameobjects_rebuild_guard;
DROP TABLE gameobjects_id_remap;
