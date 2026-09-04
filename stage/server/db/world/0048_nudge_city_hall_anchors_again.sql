-- release: 0.0.2-alpha
-- world.db schema v48: move the two city hall anchors a further 5 tiles south - the second pass
-- of the same by-eye correction v47 began, and the one that fixes the total.
--
-- WHY THIS EXISTS. v47 moved both halls 5 tiles down off the art-rect fallback anchor v45 gave
-- them, the user viewed the result in game, and called for 5 more. That is all this file is. The
-- reasoning behind the first move is written out in full in 0047 and is not repeated here: the
-- short version is that obj422 carried only the ROOF on the object layer, so the art rectangle
-- v45 fell back to measures the roof rather than the building, and centring on it anchors the
-- hall north of the plot it stands on.
--
--     1024  obj422  elvine   (137,111) -> (137,116)
--     1025  obj422  aresden  (137,107) -> (137,112)
--
-- THE NUMBER THAT MATTERS IS 10. Against the anchors v45 originally computed - 1024 at elvine
-- (137,106) and 1025 at aresden (137,102) - these two halls now sit TEN tiles south. That total,
-- not the 5 in either individual file, is the useful figure for a future reader: it is the
-- measured size of the art-rect fallback error on a roof-only cutout, arrived at over two passes
-- because the first pass was not enough.
--
-- AND IT IS AN ESTIMATE, NOT A DERIVATION. Nobody computed 10. The user stood in front of the
-- rebuilt halls, said "down", looked again, and said "down" once more; both halls took the same
-- figure both times because they are two instances of the SAME cutout carrying the same fallback
-- error. Read 10 as "what two rounds of looking converged on", and do not go hunting for the
-- formula that produced it - there isn't one.
--
-- WHAT THAT PREDICTS. Three art-rect fallback placements remain untouched, and 10 tiles south is
-- currently the best available guess for each of them if somebody stands in front of one and finds
-- it sitting high:
--     1016  obj372-373      elvine   (267,163)   from v45
--     1014  obj242-243-244  aresden  ( 86,144)   from v46
--     1018  obj376-377      aresden  (270,106)   from v46
-- They are deliberately NOT moved here, for the same reason v47 did not move them: this file
-- records what was SEEN, and nobody has looked at those three yet. A guess is not a sighting, and
-- the estimate is only as good as the assumption that they share obj422's roof-only shape.
--
-- WHAT CHANGES. Two UPDATEs, y_pos only. No insert, no delete, no renumber. The plane stays at
-- 50806 rows, the id space stays 1..1030, every object_id and every x_pos stays as it is, and the
-- other 50804 rows are untouched.
--
-- AND IT CHECKS ITSELF THE WAY v47 DID, because the same thing is true: a row COUNT cannot see a
-- coordinate change - two rows could move to the wrong tiles and every count would still balance.
-- So the whole plane is snapshotted before anything moves and DIFFED afterwards: exactly two rows
-- may differ, they must be these two, and they must differ in y_pos alone. The guard table's only
-- meaningful column is a SIGNED deviation constrained to zero, so a short result aborts as loudly
-- as a long one, and the runner wraps a migration file in a single transaction - a failed CHECK
-- rolls the whole file back and the server refuses to start rather than running on a half-
-- corrected world.
--
-- IT ALSO REFUSES TO RUN TWICE. Both halls are asserted to be at their EXPECTED v47 tile before
-- anything moves. Applied a second time - or applied to a database whose anchors someone has
-- already adjusted by other means - the before-guard fails and the file rolls back, instead of
-- quietly shifting the halls to 15 tiles. Belt and braces: the UPDATEs carry the old coordinates
-- in the WHERE and the new ones as ABSOLUTE values in the SET, never y_pos + 5, so even reached
-- without the guard they cannot compound.
--
-- The scaffolding tables carry a _v48 suffix rather than reusing v47's bare names. v47 drops its
-- own at the end so a collision cannot actually happen, but two files that build identically named
-- temporary tables invite the reader to wonder, and the suffix answers the question for free.

-- The assertion table. Every row must be zero; a deviation is signed, so a miss in either
-- direction takes the migration down with it.
CREATE TABLE gameobjects_anchor_guard_v48 (
	stage     TEXT NOT NULL,
	deviation INTEGER NOT NULL CHECK (deviation = 0)
);

-- The snapshot the diff is taken against. Declared column for column rather than created from a
-- SELECT, so map keeps its NOCASE collation and the comparison below means the same thing on both
-- sides. id is gameobjects' INTEGER PRIMARY KEY - a rowid alias - so it pairs each snapshotted row
-- with the row it came from, and a vanished or invented row cannot hide inside a matching count.
CREATE TABLE gameobjects_anchor_before_v48 (
	id        INTEGER PRIMARY KEY,
	object_id INTEGER NOT NULL,
	map       TEXT NOT NULL COLLATE NOCASE,
	x_pos     INTEGER NOT NULL,
	y_pos     INTEGER NOT NULL
);

INSERT INTO gameobjects_anchor_before_v48 (id, object_id, map, x_pos, y_pos)
	SELECT id, object_id, map, x_pos, y_pos
	FROM gameobjects;

INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'before: the plane is the 50806 rows v46 left', count(*) - 50806
	FROM gameobjects;

INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'before: the snapshot took every one of them', count(*) - 50806
	FROM gameobjects_anchor_before_v48;

-- Each hall is ONE placement in the whole plane, and it is at the tile v47 left it on. These two
-- are the re-application guard: run this file against an already-corrected database and they
-- read -1.
INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'before: 1024 is one placement, at elvine (137,111)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1024 AND map = 'elvine' AND x_pos = 137 AND y_pos = 111;

INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'before: 1025 is one placement, at aresden (137,107)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1025 AND map = 'aresden' AND x_pos = 137 AND y_pos = 107;

-- ...and nowhere else. Counting the matches above cannot see a SECOND row for the same id sitting
-- on some other tile, which would make "the two rows moved" an incomplete statement.
INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'before: 1024 and 1025 carry two placements between them and no more', count(*) - 2
	FROM gameobjects
	WHERE object_id IN (1024, 1025);

-- The corrected tile is asserted EMPTY of these ids beforehand, so every "after" reading below is
-- attributable: a hall standing at the new y when this file finishes was put there by this file.
INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'before: neither hall has been nudged the second time already', count(*)
	FROM gameobjects
	WHERE (object_id = 1024 AND y_pos = 116)
	   OR (object_id = 1025 AND y_pos = 112);

-- The correction itself. Old tile in the WHERE, new tile as an absolute in the SET.
UPDATE gameobjects
SET y_pos = 116						-- 111 + 5, and 10 below where v45 put it
WHERE object_id = 1024 AND map = 'elvine' AND x_pos = 137 AND y_pos = 111;

UPDATE gameobjects
SET y_pos = 112						-- 107 + 5, and 10 below where v45 put it
WHERE object_id = 1025 AND map = 'aresden' AND x_pos = 137 AND y_pos = 107;

INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'after: the plane is still 50806 rows', count(*) - 50806
	FROM gameobjects;

INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'after: 1024 is one placement, at elvine (137,116)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1024 AND map = 'elvine' AND x_pos = 137 AND y_pos = 116;

INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'after: 1025 is one placement, at aresden (137,112)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1025 AND map = 'aresden' AND x_pos = 137 AND y_pos = 112;

INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'after: neither hall is left behind at its v47 tile', count(*)
	FROM gameobjects
	WHERE (object_id = 1024 AND map = 'elvine'  AND x_pos = 137 AND y_pos = 111)
	   OR (object_id = 1025 AND map = 'aresden' AND x_pos = 137 AND y_pos = 107);

-- The diff. This is the guard that makes "and nothing else moved" a measurement instead of a
-- claim: every surviving row is paired with its snapshot by id and compared field by field.
INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'after: exactly 2 rows in the whole plane differ from the snapshot', count(*) - 2
	FROM gameobjects AS g
	JOIN gameobjects_anchor_before_v48 AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map
	   OR g.x_pos     <> b.x_pos
	   OR g.y_pos     <> b.y_pos;

INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'after: those 2 are the halls, y+5 and nothing else about them', count(*) - 2
	FROM gameobjects AS g
	JOIN gameobjects_anchor_before_v48 AS b ON b.id = g.id
	WHERE g.object_id = b.object_id
	  AND g.map       = b.map
	  AND g.x_pos     = b.x_pos
	  AND g.y_pos     = b.y_pos + 5
	  AND ((g.object_id = 1024 AND g.map = 'elvine'  AND g.x_pos = 137 AND g.y_pos = 116)
	    OR (g.object_id = 1025 AND g.map = 'aresden' AND g.x_pos = 137 AND g.y_pos = 112));

-- Stated on its own because it is the promise the server cares about most: an UPDATE that touched
-- x_pos or object_id would point a building at the wrong column, or at the wrong art entirely.
INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'after: no object_id, map or x_pos anywhere in the plane changed', count(*)
	FROM gameobjects AS g
	JOIN gameobjects_anchor_before_v48 AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map
	   OR g.x_pos     <> b.x_pos;

-- The join above only sees rows that exist on BOTH sides, so absence is checked from each end.
INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'after: every snapshotted row is still in the plane', count(*)
	FROM gameobjects_anchor_before_v48 AS b
	LEFT JOIN gameobjects AS g ON g.id = b.id
	WHERE g.id IS NULL;

INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'after: no row appeared that the snapshot did not have', count(*)
	FROM gameobjects AS g
	LEFT JOIN gameobjects_anchor_before_v48 AS b ON b.id = g.id
	WHERE b.id IS NULL;

-- Unchanged by construction, asserted anyway: v46 closed the id space at a dense 1..1030 and a
-- coordinate nudge has no business reopening it.
INSERT INTO gameobjects_anchor_guard_v48 (stage, deviation)
	SELECT 'after: all 1030 store cells are still placed', count(DISTINCT object_id) - 1030
	FROM gameobjects;

-- Every guard held, so the scaffolding goes. The migration is its own record.
DROP TABLE gameobjects_anchor_before_v48;
DROP TABLE gameobjects_anchor_guard_v48;
