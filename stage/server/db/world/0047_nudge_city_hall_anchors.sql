-- release: 0.0.2-alpha
-- world.db schema v47: move the two city hall anchors 5 tiles south - the first placement
-- correction on this plane that comes from SEEING a rebuilt building drawn rather than from
-- deriving it out of the 1999 data.
--
-- WHY THIS EXISTS. v45 and v46 between them placed 86 rebuilt whole-building instances, and all
-- but a handful took their anchor from the building's COLLISION FOOTPRINT - the tiles the original
-- data marks blocked underneath it, which is the building's real ground plan. Five instances had
-- no footprint to take, and fell back to the ART RECTANGLE instead: the extent of the old 32x32
-- object strips the building was cut from. v45's own comment flags them "art-rect fallback". Two
-- of those five are the city halls:
--
--     1024  obj422  elvine   (137,106)   the eye sigil hall
--     1025  obj422  aresden  (137,102)   the ankh hall
--
-- WHY THOSE TWO HAD NO FOOTPRINT. Both halls stand INSIDE the town wall. Their blocked tiles run
-- continuously into the wall's, so a footprint search finds one enormous terrain component
-- covering half the town instead of a hall-shaped rectangle, and there is no standalone footprint
-- to anchor on. Nothing is wrong with the data - the halls simply are not separable from the
-- structure they are built into.
--
-- WHY THE FALLBACK LANDS HIGH. On these buildings the object layer carried the ROOF; the lower
-- storey lived in the TILE layer (the same tile+object shape v46's comment describes for obj425,
-- obj427 and obj428). So the art rectangle measures the roof, not the building, and centring on it
-- puts the anchor above where the hall actually stands. That is exactly how it looked in game:
-- both halls sat north of their plot.
--
-- WHERE THE NUMBER COMES FROM. Not from a derivation. The user viewed both rebuilt halls in game
-- and called the correction by eye: 5 tiles down, the same figure for both - which is what you
-- would expect of two instances of the SAME cutout (obj422) carrying the same fallback error.
-- Recording that provenance is the point of this comment: it says why 2 of the 86 needed a nudge
-- when the other 84 did not, and it predicts that the remaining art-rect fallbacks will want the
-- same treatment once somebody stands in front of them. Those are 1016 obj372-373 at elvine
-- (267,163) from v45, and 1014 obj242-243-244 at aresden (86,144) and 1018 obj376-377 at aresden
-- (270,106) from v46. They are deliberately NOT moved here: this file records what was seen, not
-- what was inferred from it.
--
-- WHAT CHANGES. Two UPDATEs, y_pos only:
--     1024  elvine   (137,106) -> (137,111)
--     1025  aresden  (137,102) -> (137,107)
-- No insert, no delete, no renumber. The plane stays at 50806 rows, the id space stays 1..1030,
-- every object_id and every x_pos stays as it is, and the other 50804 rows are untouched.
--
-- AND IT CHECKS ITSELF, differently from v45 and v46. Those guarded COUNTS, which is the right
-- guard for an insert. Here the COORDINATES are the change, so a row count proves nothing at all -
-- two rows could move to the wrong tiles and every count would still balance. This file therefore
-- snapshots the whole plane before it touches anything and DIFFS it afterwards: exactly two rows
-- may differ from the snapshot, they must be these two, and they must differ in y_pos alone. The
-- guard table's only meaningful column is a SIGNED deviation constrained to zero, so a short
-- result aborts as loudly as a long one, and the runner wraps a migration file in a single
-- transaction - a failed CHECK rolls the whole file back and the server refuses to start rather
-- than running on a half-corrected world.
--
-- IT ALSO REFUSES TO RUN TWICE. Both halls are asserted to be at their EXPECTED OLD tile before
-- anything moves. Applied a second time - or applied to a database whose anchors someone has
-- already adjusted by other means - the before-guard fails and the file rolls back, instead of
-- quietly shifting the halls another 5 tiles south. Belt and braces: the UPDATEs carry the old
-- coordinates in the WHERE and the new ones as ABSOLUTE values in the SET, never y_pos + 5, so
-- even reached without the guard they cannot compound.

-- The assertion table. Every row must be zero; a deviation is signed, so a miss in either
-- direction takes the migration down with it.
CREATE TABLE gameobjects_anchor_guard (
	stage     TEXT NOT NULL,
	deviation INTEGER NOT NULL CHECK (deviation = 0)
);

-- The snapshot the diff is taken against. Declared column for column rather than created from a
-- SELECT, so map keeps its NOCASE collation and the comparison below means the same thing on both
-- sides. id is gameobjects' INTEGER PRIMARY KEY - a rowid alias - so it pairs each snapshotted row
-- with the row it came from, and a vanished or invented row cannot hide inside a matching count.
CREATE TABLE gameobjects_anchor_before (
	id        INTEGER PRIMARY KEY,
	object_id INTEGER NOT NULL,
	map       TEXT NOT NULL COLLATE NOCASE,
	x_pos     INTEGER NOT NULL,
	y_pos     INTEGER NOT NULL
);

INSERT INTO gameobjects_anchor_before (id, object_id, map, x_pos, y_pos)
	SELECT id, object_id, map, x_pos, y_pos
	FROM gameobjects;

INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'before: the plane is the 50806 rows v46 left', count(*) - 50806
	FROM gameobjects;

INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'before: the snapshot took every one of them', count(*) - 50806
	FROM gameobjects_anchor_before;

-- Each hall is ONE placement in the whole plane, and it is at the tile v45 gave it. These two are
-- the re-application guard: run this file against an already-corrected database and they read -1.
INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'before: 1024 is one placement, at elvine (137,106)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1024 AND map = 'elvine' AND x_pos = 137 AND y_pos = 106;

INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'before: 1025 is one placement, at aresden (137,102)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1025 AND map = 'aresden' AND x_pos = 137 AND y_pos = 102;

-- ...and nowhere else. Counting the matches above cannot see a SECOND row for the same id sitting
-- on some other tile, which would make "the two rows moved" an incomplete statement.
INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'before: 1024 and 1025 carry two placements between them and no more', count(*) - 2
	FROM gameobjects
	WHERE object_id IN (1024, 1025);

-- The corrected tile is asserted EMPTY of these ids beforehand, so every "after" reading below is
-- attributable: a hall standing at the new y when this file finishes was put there by this file.
INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'before: neither hall has been nudged already', count(*)
	FROM gameobjects
	WHERE (object_id = 1024 AND y_pos = 111)
	   OR (object_id = 1025 AND y_pos = 107);

-- The correction itself. Old tile in the WHERE, new tile as an absolute in the SET.
UPDATE gameobjects
SET y_pos = 111						-- 106 + 5, the elvine hall down onto its plot
WHERE object_id = 1024 AND map = 'elvine' AND x_pos = 137 AND y_pos = 106;

UPDATE gameobjects
SET y_pos = 107						-- 102 + 5, the aresden hall down onto its plot
WHERE object_id = 1025 AND map = 'aresden' AND x_pos = 137 AND y_pos = 102;

INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'after: the plane is still 50806 rows', count(*) - 50806
	FROM gameobjects;

INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'after: 1024 is one placement, at elvine (137,111)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1024 AND map = 'elvine' AND x_pos = 137 AND y_pos = 111;

INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'after: 1025 is one placement, at aresden (137,107)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1025 AND map = 'aresden' AND x_pos = 137 AND y_pos = 107;

INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'after: neither hall is left behind at its old tile', count(*)
	FROM gameobjects
	WHERE (object_id = 1024 AND map = 'elvine'  AND x_pos = 137 AND y_pos = 106)
	   OR (object_id = 1025 AND map = 'aresden' AND x_pos = 137 AND y_pos = 102);

-- The diff. This is the guard that makes "and nothing else moved" a measurement instead of a
-- claim: every surviving row is paired with its snapshot by id and compared field by field.
INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'after: exactly 2 rows in the whole plane differ from the snapshot', count(*) - 2
	FROM gameobjects AS g
	JOIN gameobjects_anchor_before AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map
	   OR g.x_pos     <> b.x_pos
	   OR g.y_pos     <> b.y_pos;

INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'after: those 2 are the halls, y+5 and nothing else about them', count(*) - 2
	FROM gameobjects AS g
	JOIN gameobjects_anchor_before AS b ON b.id = g.id
	WHERE g.object_id = b.object_id
	  AND g.map       = b.map
	  AND g.x_pos     = b.x_pos
	  AND g.y_pos     = b.y_pos + 5
	  AND ((g.object_id = 1024 AND g.map = 'elvine'  AND g.x_pos = 137 AND g.y_pos = 111)
	    OR (g.object_id = 1025 AND g.map = 'aresden' AND g.x_pos = 137 AND g.y_pos = 107));

-- Stated on its own because it is the promise the server cares about most: an UPDATE that touched
-- x_pos or object_id would point a building at the wrong column, or at the wrong art entirely.
INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'after: no object_id, map or x_pos anywhere in the plane changed', count(*)
	FROM gameobjects AS g
	JOIN gameobjects_anchor_before AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map
	   OR g.x_pos     <> b.x_pos;

-- The join above only sees rows that exist on BOTH sides, so absence is checked from each end.
INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'after: every snapshotted row is still in the plane', count(*)
	FROM gameobjects_anchor_before AS b
	LEFT JOIN gameobjects AS g ON g.id = b.id
	WHERE g.id IS NULL;

INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'after: no row appeared that the snapshot did not have', count(*)
	FROM gameobjects AS g
	LEFT JOIN gameobjects_anchor_before AS b ON b.id = g.id
	WHERE b.id IS NULL;

-- Unchanged by construction, asserted anyway: v46 closed the id space at a dense 1..1030 and a
-- coordinate nudge has no business reopening it.
INSERT INTO gameobjects_anchor_guard (stage, deviation)
	SELECT 'after: all 1030 store cells are still placed', count(DISTINCT object_id) - 1030
	FROM gameobjects;

-- Every guard held, so the scaffolding goes. The migration is its own record.
DROP TABLE gameobjects_anchor_before;
DROP TABLE gameobjects_anchor_guard;
