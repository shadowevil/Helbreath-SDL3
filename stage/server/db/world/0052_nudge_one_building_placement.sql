-- release: 0.0.2-alpha
-- world.db schema v52: move one building placement - 1019 at aresden (170,215) one tile west.
-- It was seen wrong in game from in front of it, and it is corrected ON ITS OWN ROW.
--
-- WHY THIS EXISTS. Same provenance as the nudges in v47, v48, v49, v50 and v51: the user stood in
-- front of a rebuilt building, saw it sitting off its plot, and called the direction. One building
-- was called on this pass:
--
--     1019  aresden  (170,215) -> (169,215)   x-1
--
-- 1019 is the cell v45 labelled obj378-379, a 635x481 cutout. This is the FIRST sighting of any
-- 1019 placement - unlike 1015 and 1022, which v50 moved and v51 moved again, this row has sat
-- where v45 put it ever since.
--
-- THIS IS PER SPAWN, NOT PER TYPE. The obvious reading of "1019 is one tile east of where it
-- should be" is that the offset belongs to the ART, and that every 1019 in the world therefore
-- wants the same x-1. That reading was proposed on v50 and the user rejected it in as many words:
-- "These aren't a pivot issue this is a tile placement spawn issue. This is per spawn." v50 wrote
-- that down as the standing rule for every future nudge, and this file is the rule being followed:
-- touch only the row somebody stood in front of.
--
-- The mechanism behind the rule is visible in v45 itself, which seeded all eleven 1019 placements
-- and annotated them "(5, collision)" and "(6, collision)" - each anchor was DERIVED from that
-- plot's collision footprint, and that derivation lands differently on every plot. A sighting
-- therefore tells you about the ROW that was looked at and about nothing else. With a single row
-- moving by a single tile there is not even the coincidental symmetry v50 and v51 had to warn
-- about; there is one measurement here, and it buys exactly one row.
--
-- WHAT IS DELIBERATELY LEFT ALONE. 1019 carries 11 placements and 10 of them do not move:
--
--     1019, 10 others   aresden ( 93, 74) (103,206) (228, 95) (261,168)
--                       elvine  ( 72,110) (162,187) (179,258) (195, 72) (237,181) (252,125)
--
-- Nobody has looked at any of those 10. They are not "known good" - they are UNSEEN, which is a
-- different thing, and the guards below assert they are untouched rather than leaving that as a
-- claim. Each one gets its own migration if and when somebody stands in front of it.
--
-- WHAT CHANGES. One UPDATE, x_pos only in effect - y_pos is re-stated at its existing value so the
-- SET carries the whole destination tile rather than half of it. No insert, no delete, no
-- renumber. The plane stays at the 50796 rows v49 left it, the id space stays a dense 1..1030, and
-- the other 50795 rows are untouched.
--
-- AND IT CHECKS ITSELF the way v47, v48, v50 and v51 did, for the same reason: a row COUNT cannot
-- see a coordinate change - a row could move to the wrong tile and every count would still
-- balance. So the whole plane is snapshotted before anything moves and DIFFED afterwards: exactly
-- one row may differ, it must be this one, and it must differ by exactly this delta. The guard
-- table's only meaningful column is a SIGNED deviation constrained to zero, so a short result
-- aborts as loudly as a long one, and the runner wraps a migration file in a single transaction -
-- a failed CHECK rolls the whole file back and the server refuses to start rather than running on
-- a half-corrected world.
--
-- IT ALSO REFUSES TO RUN TWICE, AND REFUSES TO RUN OUT OF ORDER. The row is asserted to be on its
-- expected v45 tile before anything moves, and the destination tile is asserted empty of its id.
-- Applied a second time the before-guard reads -1 and the file rolls back instead of walking the
-- building another tile west. Ordering is pinned from the other end by the 50796-row assertion: v49
-- is what left the plane at that count, so this file cannot run against anything earlier than the
-- world v49 settled. Belt and braces: the UPDATE carries the old coordinates in the WHERE and the
-- new ones as ABSOLUTE values in the SET, never x_pos - 1, so even reached without the guard it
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
CREATE TABLE gameobjects_spawn_guard_v52 (
	stage     TEXT NOT NULL,
	deviation INTEGER NOT NULL CHECK (deviation = 0)
);

-- The snapshot the diff is taken against. Declared column for column rather than created from a
-- SELECT, so map keeps its NOCASE collation and the comparison below means the same thing on both
-- sides. id is gameobjects' INTEGER PRIMARY KEY - a rowid alias - so it pairs each snapshotted row
-- with the row it came from, and a vanished or invented row cannot hide inside a matching count.
CREATE TABLE gameobjects_spawn_before_v52 (
	id        INTEGER PRIMARY KEY,
	object_id INTEGER NOT NULL,
	map       TEXT NOT NULL COLLATE NOCASE,
	x_pos     INTEGER NOT NULL,
	y_pos     INTEGER NOT NULL
);

INSERT INTO gameobjects_spawn_before_v52 (id, object_id, map, x_pos, y_pos)
	SELECT id, object_id, map, x_pos, y_pos
	FROM gameobjects;

INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'before: the plane is the 50796 rows v49 left', count(*) - 50796
	FROM gameobjects;

INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'before: the snapshot took every one of them', count(*) - 50796
	FROM gameobjects_spawn_before_v52;

-- The building being moved is ONE placement on the tile v45 put it on. This is both the
-- re-application guard and the ordering guard: run this file twice, or run it against a database
-- that never reached v45's placements, and it reads -1.
INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'before: 1019 is one placement, on its v45 tile aresden (170,215)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1019 AND map = 'aresden' AND x_pos = 170 AND y_pos = 215;

-- The population being scoped. Stated up front so "10 of these 11 do not move" below is measured
-- against a known total rather than against whatever the table happens to hold.
INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'before: 1019 carries 11 placements in the world', count(*) - 11
	FROM gameobjects WHERE object_id = 1019;

-- The corrected tile is asserted EMPTY of its id beforehand, so every "after" reading below is
-- attributable: a building standing on the new tile when this file finishes was put there by this
-- file.
INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'before: the building has not been nudged already', count(*)
	FROM gameobjects
	WHERE object_id = 1019 AND map = 'aresden' AND x_pos = 169 AND y_pos = 215;

-- The correction itself. Old tile in the WHERE, new tile as absolutes in the SET. One statement
-- per SIGHTING - which is one statement, for one row, by construction.
UPDATE gameobjects
SET x_pos = 169, y_pos = 215				-- x-1, y unchanged from (170,215)
WHERE object_id = 1019 AND map = 'aresden' AND x_pos = 170 AND y_pos = 215;

INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'after: the plane is still 50796 rows', count(*) - 50796
	FROM gameobjects;

INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'after: 1019 is one placement, at aresden (169,215)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1019 AND map = 'aresden' AND x_pos = 169 AND y_pos = 215;

INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'after: the building is not left behind on its v45 tile', count(*)
	FROM gameobjects
	WHERE object_id = 1019 AND map = 'aresden' AND x_pos = 170 AND y_pos = 215;

-- The diff. This is the guard that makes "and nothing else moved" a measurement instead of a
-- claim: every surviving row is paired with its snapshot by id and compared field by field.
INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'after: exactly 1 row in the whole plane differs from the snapshot', count(*) - 1
	FROM gameobjects AS g
	JOIN gameobjects_spawn_before_v52 AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map
	   OR g.x_pos     <> b.x_pos
	   OR g.y_pos     <> b.y_pos;

INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'after: that 1 is this building, by exactly this delta', count(*) - 1
	FROM gameobjects AS g
	JOIN gameobjects_spawn_before_v52 AS b ON b.id = g.id
	WHERE g.object_id = b.object_id
	  AND g.map       = b.map
	  AND g.object_id = 1019 AND g.map = 'aresden'
	  AND g.x_pos = b.x_pos - 1 AND g.y_pos = b.y_pos
	  AND g.x_pos = 169 AND g.y_pos = 215;

-- THE SCOPING ASSERTION, and the reason this file exists in the shape it does. Of the 11
-- placements 1019 carries, exactly 1 moved and the other 10 are byte-identical to the snapshot.
-- Both directions are stated: a count of what moved cannot notice a row that ALSO moved and
-- happened to keep the total looking right elsewhere.
INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'after: of the 11 placements of 1019, exactly 1 moved', count(*) - 1
	FROM gameobjects AS g
	JOIN gameobjects_spawn_before_v52 AS b ON b.id = g.id
	WHERE g.object_id = 1019
	  AND (g.x_pos <> b.x_pos OR g.y_pos <> b.y_pos);

INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'after: the other 10 sit exactly where the snapshot left them', count(*) - 10
	FROM gameobjects AS g
	JOIN gameobjects_spawn_before_v52 AS b ON b.id = g.id
	WHERE g.object_id = 1019
	  AND g.map   = b.map
	  AND g.x_pos = b.x_pos
	  AND g.y_pos = b.y_pos;

-- Stated on its own because it is the promise the server cares about most: an UPDATE that touched
-- object_id or map would point a building at the wrong art, or move it to another town entirely.
INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'after: no object_id or map anywhere in the plane changed', count(*)
	FROM gameobjects AS g
	JOIN gameobjects_spawn_before_v52 AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map;

-- The join above only sees rows that exist on BOTH sides, so absence is checked from each end.
INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'after: every snapshotted row is still in the plane', count(*)
	FROM gameobjects_spawn_before_v52 AS b
	LEFT JOIN gameobjects AS g ON g.id = b.id
	WHERE g.id IS NULL;

INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'after: no row appeared that the snapshot did not have', count(*)
	FROM gameobjects AS g
	LEFT JOIN gameobjects_spawn_before_v52 AS b ON b.id = g.id
	WHERE b.id IS NULL;

-- Unchanged by construction, asserted anyway: v46 closed the id space at a dense 1..1030 and a
-- coordinate nudge has no business reopening it.
INSERT INTO gameobjects_spawn_guard_v52 (stage, deviation)
	SELECT 'after: all 1030 store cells are still placed', count(DISTINCT object_id) - 1030
	FROM gameobjects;

-- Every guard held, so the scaffolding goes. The migration is its own record.
DROP TABLE gameobjects_spawn_before_v52;
DROP TABLE gameobjects_spawn_guard_v52;
