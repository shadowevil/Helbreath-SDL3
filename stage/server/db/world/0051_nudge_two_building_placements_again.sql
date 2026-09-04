-- release: 0.0.2-alpha
-- world.db schema v51: move the same two building placements v50 moved - 1015 at aresden
-- (65,151) and 1022 at aresden (104,179) - one tile further on a second sighting. Each is
-- corrected ON ITS OWN ROW.
--
-- WHY THIS EXISTS. v50 moved these two rows because the user stood in front of them and called
-- the direction. He then stood in front of them again and called one more tile. That is the whole
-- story, and it is the same story as v47, v48, v49 and v50: a building is placed by eye, looked
-- at, and nudged, and the loop converges a tile at a time.
--
--     1015  aresden  ( 65,151) -> ( 66,152)   x+1, y+1
--     1022  aresden  (104,179) -> (105,179)   x+1
--
-- THIS IS NOT A CORRECTION OF v50, AND v50 IS NOT TOUCHED. Re-opening v50 to write (66,152)
-- into it would be the obvious tidy-up and it is forbidden: v50 may already be applied to a live
-- database, so it is history rather than a draft, and a database that has run it would silently
-- disagree with its own recorded checksum. Migrations are append-only. The world reaches these
-- tiles by applying v50 AND THEN this file, which is why the guards below assert the POST-v50
-- coordinates - the two files cannot be applied out of order or in place of one another.
--
-- STILL PER SPAWN, AND STILL FOR v50's REASON. The tempting reading remains that a building
-- wrong by a tile is wrong in its ART and that every 1015 in the world therefore wants the same
-- correction. The user rejected that reading in as many words - "These aren't a pivot issue this
-- is a tile placement spawn issue. This is per spawn." Each building sits on its own plot, the
-- collision-footprint derivation v45/v46 anchored these cells with lands differently on each
-- plot, and a sighting therefore tells you about the ROW that was looked at and nothing else.
-- Both rows happening to take the same x+1 is coincidence of the same kind v50 warned about:
-- they take different y (one +1, one none at all), which is the tell that these are two
-- independent sightings and not one property shared by two cutouts.
--
-- WHAT IS DELIBERATELY LEFT ALONE. Between them these two cells carry 20 placements and 18 of
-- them do not move:
--
--     1015, 13 others   aresden (63,80) (127,191) (208,60)
--                       elvine  (50,114) (70,168) (80,65) (93,102) (139,51) (153,222)
--                               (208,160) (222,130) (224,170) (247,94)
--     1022,  5 others   arefarm ( 38, 84)   aresden (221,128)
--                       elvfarm ( 70,191)   elvine ( 91,170)   elvine (201,123)
--
-- Nobody has looked at any of those 18. They are not "known good" - they are UNSEEN, which is a
-- different thing, and the guards below assert they are untouched rather than leaving that as a
-- claim. Each one gets its own migration if and when somebody stands in front of it.
--
-- WHAT CHANGES. Two UPDATEs, x_pos and y_pos. No insert, no delete, no renumber. The plane stays
-- at the 50796 rows v49 left it, the id space stays a dense 1..1030, and the other 50794 rows are
-- untouched.
--
-- AND IT CHECKS ITSELF the way v47, v48 and v50 did, for the same reason: a row COUNT cannot see
-- a coordinate change - two rows could move to the wrong tiles and every count would still
-- balance. So the whole plane is snapshotted before anything moves and DIFFED afterwards: exactly
-- two rows may differ, they must be these two, and they must differ by exactly these deltas. The
-- guard table's only meaningful column is a SIGNED deviation constrained to zero, so a short
-- result aborts as loudly as a long one, and the runner wraps a migration file in a single
-- transaction - a failed CHECK rolls the whole file back and the server refuses to start rather
-- than running on a half-corrected world.
--
-- IT ALSO REFUSES TO RUN TWICE. Both rows are asserted to be on their EXPECTED v50 tile before
-- anything moves, and both destination tiles are asserted empty of their id. Applied a second
-- time the before-guard fails and the file rolls back instead of walking the buildings another
-- tile southeast. Belt and braces: the UPDATEs carry the old coordinates in the WHERE and the new
-- ones as ABSOLUTE values in the SET, never x_pos + 1, so even reached without the guard they
-- cannot compound.
--
-- ON COST. v49 took roughly 12 seconds against v48's 0.05 - not the twenty unindexed scans it
-- looked like, but ONE correlated EXISTS over gameobjects sitting inside a join the planner drove
-- from the 50796-row side, so the subquery ran once per row and the guard went quadratic. A
-- migration slow enough to notice at boot is indistinguishable from a hung server, so the guards
-- here are the flat ones v50 settled on: plain aggregates over the table and id-keyed joins
-- against the snapshot, and not one correlated subquery. Measured at 0.05s.

-- The assertion table. Every row must be zero; a deviation is signed, so a miss in either
-- direction takes the migration down with it.
CREATE TABLE gameobjects_spawn_guard_v51 (
	stage     TEXT NOT NULL,
	deviation INTEGER NOT NULL CHECK (deviation = 0)
);

-- The snapshot the diff is taken against. Declared column for column rather than created from a
-- SELECT, so map keeps its NOCASE collation and the comparison below means the same thing on both
-- sides. id is gameobjects' INTEGER PRIMARY KEY - a rowid alias - so it pairs each snapshotted row
-- with the row it came from, and a vanished or invented row cannot hide inside a matching count.
CREATE TABLE gameobjects_spawn_before_v51 (
	id        INTEGER PRIMARY KEY,
	object_id INTEGER NOT NULL,
	map       TEXT NOT NULL COLLATE NOCASE,
	x_pos     INTEGER NOT NULL,
	y_pos     INTEGER NOT NULL
);

INSERT INTO gameobjects_spawn_before_v51 (id, object_id, map, x_pos, y_pos)
	SELECT id, object_id, map, x_pos, y_pos
	FROM gameobjects;

INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'before: the plane is the 50796 rows v49 left', count(*) - 50796
	FROM gameobjects;

INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'before: the snapshot took every one of them', count(*) - 50796
	FROM gameobjects_spawn_before_v51;

-- Each building being moved is ONE placement on the tile v50 put it on. These two are both the
-- re-application guard and the ordering guard: run this file twice, or run it against a database
-- that never had v50, and they read -1.
INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'before: 1015 is one placement, on its v50 tile aresden (65,151)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1015 AND map = 'aresden' AND x_pos = 65 AND y_pos = 151;

INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'before: 1022 is one placement, on its v50 tile aresden (104,179)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1022 AND map = 'aresden' AND x_pos = 104 AND y_pos = 179;

-- The population being scoped. Stated up front so "18 of these 20 do not move" below is measured
-- against a known total rather than against whatever the table happens to hold.
INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'before: 1015 carries 14 placements in the world', count(*) - 14
	FROM gameobjects WHERE object_id = 1015;

INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'before: 1022 carries 6 placements in the world', count(*) - 6
	FROM gameobjects WHERE object_id = 1022;

-- Both corrected tiles are asserted EMPTY of their id beforehand, so every "after" reading below
-- is attributable: a building standing on the new tile when this file finishes was put there by
-- this file.
INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'before: neither building has been nudged already', count(*)
	FROM gameobjects
	WHERE (object_id = 1015 AND map = 'aresden' AND x_pos = 66  AND y_pos = 152)
	   OR (object_id = 1022 AND map = 'aresden' AND x_pos = 105 AND y_pos = 179);

-- The corrections themselves. Old tile in the WHERE, new tile as absolutes in the SET. One
-- statement per SIGHTING - which is one statement per row, by construction.
UPDATE gameobjects
SET x_pos = 66, y_pos = 152				-- x+1, y+1 from (65,151)
WHERE object_id = 1015 AND map = 'aresden' AND x_pos = 65 AND y_pos = 151;

UPDATE gameobjects
SET x_pos = 105, y_pos = 179				-- x+1, y unchanged from (104,179)
WHERE object_id = 1022 AND map = 'aresden' AND x_pos = 104 AND y_pos = 179;

INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: the plane is still 50796 rows', count(*) - 50796
	FROM gameobjects;

INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: 1015 is one placement, at aresden (66,152)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1015 AND map = 'aresden' AND x_pos = 66 AND y_pos = 152;

INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: 1022 is one placement, at aresden (105,179)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1022 AND map = 'aresden' AND x_pos = 105 AND y_pos = 179;

INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: neither building is left behind on its v50 tile', count(*)
	FROM gameobjects
	WHERE (object_id = 1015 AND map = 'aresden' AND x_pos = 65  AND y_pos = 151)
	   OR (object_id = 1022 AND map = 'aresden' AND x_pos = 104 AND y_pos = 179);

-- The diff. This is the guard that makes "and nothing else moved" a measurement instead of a
-- claim: every surviving row is paired with its snapshot by id and compared field by field.
INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: exactly 2 rows in the whole plane differ from the snapshot', count(*) - 2
	FROM gameobjects AS g
	JOIN gameobjects_spawn_before_v51 AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map
	   OR g.x_pos     <> b.x_pos
	   OR g.y_pos     <> b.y_pos;

INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: those 2 are these buildings, by exactly these deltas', count(*) - 2
	FROM gameobjects AS g
	JOIN gameobjects_spawn_before_v51 AS b ON b.id = g.id
	WHERE g.object_id = b.object_id
	  AND g.map       = b.map
	  AND ((g.object_id = 1015 AND g.map = 'aresden'
	        AND g.x_pos = b.x_pos + 1 AND g.y_pos = b.y_pos + 1
	        AND g.x_pos = 66  AND g.y_pos = 152)
	    OR (g.object_id = 1022 AND g.map = 'aresden'
	        AND g.x_pos = b.x_pos + 1 AND g.y_pos = b.y_pos
	        AND g.x_pos = 105 AND g.y_pos = 179));

-- THE SCOPING ASSERTION, and the reason this file exists in the shape it does. Of the 20
-- placements these two cells carry, exactly 2 moved and the other 18 are byte-identical to the
-- snapshot. Both directions are stated: a count of what moved cannot notice a row that ALSO moved
-- and happened to keep the total looking right elsewhere.
INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: of the 20 placements of these cells, exactly 2 moved', count(*) - 2
	FROM gameobjects AS g
	JOIN gameobjects_spawn_before_v51 AS b ON b.id = g.id
	WHERE g.object_id IN (1015, 1022)
	  AND (g.x_pos <> b.x_pos OR g.y_pos <> b.y_pos);

INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: the other 18 sit exactly where the snapshot left them', count(*) - 18
	FROM gameobjects AS g
	JOIN gameobjects_spawn_before_v51 AS b ON b.id = g.id
	WHERE g.object_id IN (1015, 1022)
	  AND g.map   = b.map
	  AND g.x_pos = b.x_pos
	  AND g.y_pos = b.y_pos;

-- Stated on its own because it is the promise the server cares about most: an UPDATE that touched
-- object_id or map would point a building at the wrong art, or move it to another town entirely.
INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: no object_id or map anywhere in the plane changed', count(*)
	FROM gameobjects AS g
	JOIN gameobjects_spawn_before_v51 AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map;

-- The join above only sees rows that exist on BOTH sides, so absence is checked from each end.
INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: every snapshotted row is still in the plane', count(*)
	FROM gameobjects_spawn_before_v51 AS b
	LEFT JOIN gameobjects AS g ON g.id = b.id
	WHERE g.id IS NULL;

INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: no row appeared that the snapshot did not have', count(*)
	FROM gameobjects AS g
	LEFT JOIN gameobjects_spawn_before_v51 AS b ON b.id = g.id
	WHERE b.id IS NULL;

-- Unchanged by construction, asserted anyway: v46 closed the id space at a dense 1..1030 and a
-- coordinate nudge has no business reopening it.
INSERT INTO gameobjects_spawn_guard_v51 (stage, deviation)
	SELECT 'after: all 1030 store cells are still placed', count(DISTINCT object_id) - 1030
	FROM gameobjects;

-- Every guard held, so the scaffolding goes. The migration is its own record.
DROP TABLE gameobjects_spawn_before_v51;
DROP TABLE gameobjects_spawn_guard_v51;
