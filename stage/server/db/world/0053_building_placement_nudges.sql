-- release: 0.0.2-alpha
-- world.db schema v53: the settled building placements. It MOVES 32 placements from the exact tile
-- they sit on to the exact tile they belong on, and REMOVES 2 placements that are not buildings at
-- all. Ordinary append-only migration: it runs once, it asserts where every row starts as well as
-- where it ends, and re-running it is neither supported nor needed.
--
-- WHERE THE NUMBERS CAME FROM. Getting a rebuilt building onto its plot is done by eye - place it,
-- walk in front of it, see it sitting a tile off, call the direction, look again. Nobody can read
-- the correct anchor off a collision footprint by hand, so that loop is the only method there is.
-- It ran across two towns and a farm over one session, and while it ran this file was a RE-RUNNABLE
-- one: the block below was edited in place and the database wound back a version and re-applied,
-- rather than paying a permanent migration per sighting the way v47 through v52 each did. That was
-- a deliberate exception the user asked for in as many words - "We can collapse the little nudges
-- into a single migration just keep resetting the version until it's where we want" - and it ended
-- when the tuning ended. What is left is this: one migration holding the FINAL positions and not the
-- path taken to them.
--
-- The source coordinates below are not transcribed from those notes. They were derived by replaying
-- 0001..0052 into a clean database and reading the plane, then checked to reproduce the tuned world
-- exactly - the replay's 50794 rows match the tuned database row for row, id for id.
--
-- WHY EXACT SOURCE TILES. While the file was re-runnable it could not name where a row started,
-- because after one pass the row had moved; it resolved each target to the nearest placement of that
-- display_id instead. Proximity was the right rule for a file applied repeatedly and is the wrong
-- rule for one applied once, where it can only lose information: display_id + map is not unique
-- (1019 alone carries five placements in aresden), so naming both ends is what makes each line say
-- WHICH placement it means, without a radius, a tie-break, or a search. A line that no longer
-- matches the world is then a loud failure rather than a quiet re-resolution onto a neighbour.
--
-- THIS IS PER SPAWN, NOT PER TYPE. The obvious reading of "1015 keeps landing a tile right and two
-- down" is that the offset belongs to the ART, and that every 1015 in the world wants the same
-- correction. That reading was proposed during the loop and the user rejected it in as many words:
-- "These aren't a pivot issue this is a tile placement spawn issue. This is per spawn." The
-- mechanism is visible in v45, which seeded every placement annotated "(N, collision)" - each anchor
-- was DERIVED from that plot's collision footprint, and that derivation lands differently on every
-- plot. Eight 1015 rows below happen to share x-1 y-2 and seven others do not. A sighting tells you
-- about the ROW that was looked at and nothing else, so every row below is one somebody stood in
-- front of. The rest are not "known good", they are UNSEEN.
--
-- WHAT THE REMOVALS ARE - the art-rect fallback artefact. v45 and v46 derived each building's anchor
-- from its collision footprint, and where no collision data survived they fell back to the ART
-- RECTANGLE. Those fallback anchors do not describe a second building; they describe the same
-- building a second time, badly. 1018 aresden (270,106) is one, called by the user standing at
-- (266,105) with a correctly placed 1018 at (250,107) to their left and this one duplicating it to
-- their right. 1018 aresden (44,94) is the other, and it is NOT a fallback - v45 derived it from a
-- collision footprint - so the split-cluster artefact is not confined to the fallbacks. Both were
-- stood in front of. Nothing is removed here that somebody has not looked at.
--
-- Two candidates that were suspected and then cleared stay in the world: 1016 elvine (267,163) is
-- still the last untouched fallback anchor and has not been looked at, and the 1015 elvine pair at
-- (208,160) / (224,170) looked like the same split-cluster signature until both were visited and
-- both turned out to be real buildings - they are the two 1015 elvine rows below.
--
-- REMOVALS RUN FIRST, and the order is load-bearing. Take them the other way round and a move whose
-- source a removal then deletes would leave the "every moved row sits on its destination" guard
-- joining against nothing and reading a contented zero. With the plane already reduced, the move
-- instead matches NOTHING and the "every move matches exactly one placement" guard aborts, which is
-- the loud failure that case deserves.
--
-- WHAT IT CHECKS. A row COUNT cannot see a coordinate change, and a typo in the block below has to
-- fail loudly rather than land a building in the sea:
--
--   - every move and every removal names a registered map, with bounds on record, and both its
--     source and its destination land inside them;
--   - every move matches EXACTLY ONE placement on its source tile, and no two moves the same row;
--   - every removal matches EXACTLY ONE placement - unlike the re-runnable file this replaces, a
--     removal that matches nothing is a fault here, because this file runs once against a known
--     world and there is no legitimate already-gone case;
--   - the plane ends at exactly the snapshot count minus the removals;
--   - after the file runs, NO row anywhere still sits on a removed tile;
--   - no object_id and no map anywhere changed - a move that did either would point a building at
--     the wrong art or move it to another town;
--   - the id space is the dense 1..1030 v46 closed, before and after. That constant is the shape of
--     the id space, not a row count: every display_id must keep at least one placement, so a removal
--     that emptied a cell would take a building out of the world entirely and trips this guard;
--   - every moved row ends the file sitting EXACTLY on its destination tile;
--   - and nothing else in the plane moved: every row that differs from the pre-flight snapshot is
--     one of the 32 this file moved.
--
-- The guard table's only meaningful column is a SIGNED deviation constrained to zero, so a short
-- result aborts as loudly as a long one, and the runner wraps a migration file in a single
-- transaction - a failed CHECK rolls the whole file back and the server refuses to start rather than
-- running on a half-corrected world.
--
-- ON COST. v49 took roughly 12 seconds against v48's 0.05 - not the twenty unindexed scans it looked
-- like, but ONE correlated EXISTS over gameobjects sitting inside a join the planner drove from the
-- 50796-row side, so the subquery ran once per row and the guard went quadratic. A migration slow
-- enough to notice at boot is indistinguishable from a hung server, so the guards here are flat:
-- plain aggregates over the table, id-keyed joins against the snapshot, and joins to gameobjects
-- that cost ONE pass each. Not one correlated subquery over gameobjects, which is the property that
-- matters. The block tables are the indexed side of every join, so adding rows to the block does not
-- add passes over the plane.


-- THE MOVES. One row per building placement, naming the tile it sits on now and the tile it must end
-- up on. Both ends are asserted, so a line that has gone stale takes the migration down.
CREATE TABLE nudge_moves_v53 (
	display_id INTEGER NOT NULL,		-- gameobjects.object_id, the registry display id
	map        TEXT    NOT NULL COLLATE NOCASE,
	from_x     INTEGER NOT NULL,		-- the tile the placement sits on before this file runs
	from_y     INTEGER NOT NULL,
	to_x       INTEGER NOT NULL,		-- the tile it must sit on after
	to_y       INTEGER NOT NULL,
	UNIQUE (display_id, map, from_x, from_y)
);

INSERT INTO nudge_moves_v53 (display_id, map, from_x, from_y, to_x, to_y) VALUES
	(1019, 'aresden', 169, 215,   168, 215),		-- called twice off its plot; v50 and v51 each paid a migration for one of those
	(1019, 'aresden', 228,  95,   230,  96),		-- called from (235,100)
	(1016, 'aresden', 229,  69,   230,  69),		-- called from (231,75)
	(1015, 'aresden', 208,  60,   206,  59),		-- called from (203,64)
	(1019, 'aresden',  93,  74,    91,  74),		-- called from (94,78)
	(1015, 'aresden',  63,  80,    62,  78),		-- two sightings from (66,82)
	(1016, 'aresden',  47,  84,    46,  82),		-- two sightings, from (50,91) then (44,87). Sits above the (44,94) phantom removed below
	(1017, 'aresden',  48, 140,    48, 139),		-- called from (50,144)
	(1027, 'elvfarm',  88, 141,    88, 142),		-- called from (93,149). The only non-town target - see the elvfarm bounds row
	(1015, 'elvine',  139,  51,   138,  49),		-- two sightings from (141,54)
	(1023, 'elvine',  174,  71,   173,  71),		-- called from (184,74) as "the building to the left"; 1019 at (195,72) was the other candidate
	(1019, 'elvine',  195,  72,   193,  71),		-- called from (196,75)
	(1015, 'elvine',   80,  65,    79,  65),		-- called from (83,70)
	(1017, 'elvine',   67,  53,    67,  55),		-- called from (68,59) as "above me"
	(1019, 'elvine',   72, 110,    70, 109),		-- called from (71,113)
	(1015, 'elvine',   50, 114,    49, 113),		-- called from (53,118)
	(1017, 'elvine',   50, 155,    50, 154),		-- called from (51,158)
	(1015, 'elvine',   70, 168,    68, 167),		-- called from (69,172)
	(1017, 'elvine',  141, 174,   142, 176),		-- two sightings from (142,180)
	(1019, 'elvine',  162, 187,   160, 187),		-- called from (160,191)
	(1018, 'elvine',  185, 172,   188, 173),		-- called from (187,176)
	(1015, 'elvine',  153, 222,   152, 220),		-- called from (154,227)
	(1018, 'elvine',  179, 221,   180, 223),		-- called from (179,225)
	(1019, 'elvine',  179, 258,   177, 256),		-- two calls from (178,261)
	(1017, 'elvine',  192, 242,   191, 240),		-- called from (194,245)
	(1019, 'elvine',  237, 181,   238, 180),		-- called from (245,185)
	(1015, 'elvine',  224, 170,   223, 168),		-- called from (219,165). NOT the (208,160) twin below
	(1015, 'elvine',  208, 160,   207, 158),		-- the (208,160) twin, and a REAL building - looked at from (210,164), not a phantom
	(1021, 'elvine',  224, 148,   224, 147),		-- called from (228,153)
	(1015, 'elvine',  222, 130,   221, 128),		-- called from (214,130)
	(1015, 'elvine',  247,  94,   246,  92),		-- called from (247,98)
	(1019, 'elvine',  252, 125,   250, 124);		-- called from (251,128)

-- THE REMOVALS. One row per placement being DELETED, naming the exact tile it sits on. See the
-- header: these are art-rect and split-cluster artefacts, not buildings.
CREATE TABLE nudge_removals_v53 (
	display_id INTEGER NOT NULL,		-- gameobjects.object_id, the registry display id
	map        TEXT    NOT NULL COLLATE NOCASE,
	x          INTEGER NOT NULL,		-- the exact tile the doomed row sits on
	y          INTEGER NOT NULL,
	UNIQUE (display_id, map, x, y)
);

INSERT INTO nudge_removals_v53 (display_id, map, x, y) VALUES
	(1018, 'aresden', 270, 106),		-- v46 art-rect fallback; duplicates the (250,107) collision row
	(1018, 'aresden',  44,  94);		-- phantom under the (47,84) building, called from (50,91). NOT a
										-- fallback anchor - v45 derived it from a collision footprint -
										-- so the split-cluster artefact is not confined to the fallbacks

-- MAP BOUNDS, so a fat-fingered coordinate cannot name a tile outside the world. Width and height
-- are the .map header values (stage/shared/maps/<map>.map); a tile is valid at 0..width-1 /
-- 0..height-1. A map named above but missing here aborts the migration rather than skipping the
-- check.
CREATE TABLE nudge_map_bounds_v53 (
	map    TEXT NOT NULL PRIMARY KEY COLLATE NOCASE,
	width  INTEGER NOT NULL,
	height INTEGER NOT NULL
);

INSERT INTO nudge_map_bounds_v53 (map, width, height) VALUES
	('aresden', 300, 300),
	('elvine',  300, 300),
	('arefarm', 250, 250),		-- the farms are 250x250, not 300x300 - read from the .map headers
	('elvfarm', 250, 250);


-- The assertion table. Every row must be zero; a deviation is signed, so a miss in either direction
-- takes the migration down with it.
CREATE TABLE nudge_guard_v53 (
	stage     TEXT NOT NULL,
	deviation INTEGER NOT NULL CHECK (deviation = 0)
);

-- The snapshot the diff is taken against, taken BEFORE the removals so the deletions are inside the
-- diff rather than outside it. Declared column for column rather than created from a SELECT, so map
-- keeps its NOCASE collation and the comparison below means the same thing on both sides. id is
-- gameobjects' INTEGER PRIMARY KEY - a rowid alias - so it pairs each snapshotted row with the row
-- it came from, and a vanished or invented row cannot hide inside a matching count.
CREATE TABLE nudge_before_v53 (
	id        INTEGER PRIMARY KEY,
	object_id INTEGER NOT NULL,
	map       TEXT NOT NULL COLLATE NOCASE,
	x_pos     INTEGER NOT NULL,
	y_pos     INTEGER NOT NULL
);

INSERT INTO nudge_before_v53 (id, object_id, map, x_pos, y_pos)
	SELECT id, object_id, map, x_pos, y_pos
	FROM gameobjects;

INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: the snapshot took every row in the plane',
	       (SELECT count(*) FROM nudge_before_v53) - (SELECT count(*) FROM gameobjects);

-- The base is the world v46 closed, checked on the way in as well as on the way out. This is what
-- catches the file running against the wrong database.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: the id space is the dense 1..1030 v46 closed',
	       count(DISTINCT object_id) - 1030
	FROM gameobjects;

-- The block is what it says it is. Both counts are fixed for a once-only file, so they are pinned
-- rather than merely checked non-empty: an editing accident that dropped a line would otherwise pass
-- every guard below in silence, because a file that moves 31 rows correctly moves them correctly.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: the block holds exactly 32 moves', count(*) - 32
	FROM nudge_moves_v53;

INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: the block holds exactly 2 removals', count(*) - 2
	FROM nudge_removals_v53;

-- Every move and every removal names a map the world actually has, and has bounds on record so the
-- bounds checks below cannot be skipped by omission.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: every move names a registered map', count(*)
	FROM nudge_moves_v53 AS n
	LEFT JOIN maps AS m ON m.internal_name = n.map
	WHERE m.id IS NULL;

INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: every removal names a registered map', count(*)
	FROM nudge_removals_v53 AS d
	LEFT JOIN maps AS m ON m.internal_name = d.map
	WHERE m.id IS NULL;

INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: every move map has bounds on record', count(*)
	FROM nudge_moves_v53 AS n
	LEFT JOIN nudge_map_bounds_v53 AS b ON b.map = n.map
	WHERE b.map IS NULL;

INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: every removal map has bounds on record', count(*)
	FROM nudge_removals_v53 AS d
	LEFT JOIN nudge_map_bounds_v53 AS b ON b.map = d.map
	WHERE b.map IS NULL;

-- And every tile named lands inside them - source and destination both, since a typo in either
-- column is equally capable of putting a building in the sea.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: every move tile is inside its map', count(*)
	FROM nudge_moves_v53 AS n
	JOIN nudge_map_bounds_v53 AS b ON b.map = n.map
	WHERE n.from_x < 0 OR n.from_x >= b.width
	   OR n.from_y < 0 OR n.from_y >= b.height
	   OR n.to_x   < 0 OR n.to_x   >= b.width
	   OR n.to_y   < 0 OR n.to_y   >= b.height;

INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: every removal tile is inside its map', count(*)
	FROM nudge_removals_v53 AS d
	JOIN nudge_map_bounds_v53 AS b ON b.map = d.map
	WHERE d.x < 0 OR d.x >= b.width
	   OR d.y < 0 OR d.y >= b.height;

-- THE REMOVAL RESOLUTION. Exact match on all four columns. One pass over the plane probing the
-- removals block's UNIQUE index, so the cost does not grow as removals accumulate.
CREATE TABLE nudge_removals_resolved_v53 (
	removal_key TEXT    NOT NULL,		-- which block line this came from, for the guards
	id          INTEGER NOT NULL		-- gameobjects.id of the placement being deleted
);

INSERT INTO nudge_removals_resolved_v53 (removal_key, id)
	SELECT d.display_id || '@' || d.map || '(' || d.x || ',' || d.y || ')', g.id
	FROM nudge_removals_v53 AS d
	JOIN gameobjects AS g
	  ON g.object_id = d.display_id
	 AND g.map       = d.map
	 AND g.x_pos     = d.x
	 AND g.y_pos     = d.y;

-- Exactly one row per removal - no more, and unlike the re-runnable file this replaces, no fewer.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: every removal matched exactly one placement',
	       (SELECT count(*) FROM nudge_removals_resolved_v53)
	     - (SELECT count(*) FROM nudge_removals_v53);

INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: no removal matched more than one placement',
	       count(*) - count(DISTINCT removal_key)
	FROM nudge_removals_resolved_v53;

DELETE FROM gameobjects
WHERE id IN (SELECT id FROM nudge_removals_resolved_v53);

-- THE MOVE RESOLUTION, against the plane the removals left behind. Exact match on all four source
-- columns, so this is one pass over gameobjects probing the moves block's UNIQUE index.
CREATE TABLE nudge_resolved_v53 (
	move_key TEXT    NOT NULL,		-- which block line this came from, for the guards
	id       INTEGER NOT NULL,		-- gameobjects.id of the placement being moved
	to_x     INTEGER NOT NULL,
	to_y     INTEGER NOT NULL
);

INSERT INTO nudge_resolved_v53 (move_key, id, to_x, to_y)
	SELECT n.display_id || '@' || n.map || '(' || n.from_x || ',' || n.from_y || ')',
	       g.id, n.to_x, n.to_y
	FROM nudge_moves_v53 AS n
	JOIN gameobjects AS g
	  ON g.object_id = n.display_id
	 AND g.map       = n.map
	 AND g.x_pos     = n.from_x
	 AND g.y_pos     = n.from_y;

-- Exactly one placement per move. A short count is a line that has gone stale - the row is not where
-- the file says it is - and a long one means two placements share a tile, which v49 cleared out of
-- this plane and which nothing should have put back.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: every move matched exactly one placement',
	       (SELECT count(*) FROM nudge_resolved_v53) - (SELECT count(*) FROM nudge_moves_v53);

INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: no move matched more than one placement',
	       count(*) - count(DISTINCT move_key)
	FROM nudge_resolved_v53;

INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'before: no two moves name the same placement',
	       count(*) - count(DISTINCT id)
	FROM nudge_resolved_v53;

UPDATE gameobjects
SET x_pos = (SELECT r.to_x FROM nudge_resolved_v53 AS r WHERE r.id = gameobjects.id),
    y_pos = (SELECT r.to_y FROM nudge_resolved_v53 AS r WHERE r.id = gameobjects.id)
WHERE id IN (SELECT id FROM nudge_resolved_v53);

-- The plane is the snapshot less exactly the rows the removals took.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'after: the plane is the snapshot less the removals',
	       (SELECT count(*) FROM gameobjects)
	     - (SELECT count(*) FROM nudge_before_v53)
	     + (SELECT count(*) FROM nudge_removals_resolved_v53);

-- Every moved row sits EXACTLY on its destination. This is the check the whole file exists for.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'after: every moved placement sits on its destination tile', count(*)
	FROM nudge_resolved_v53 AS r
	JOIN gameobjects AS g ON g.id = r.id
	WHERE g.x_pos <> r.to_x OR g.y_pos <> r.to_y;

-- And nothing at all is left standing on a removed tile - not the deleted row, and not some other
-- placement that happened to share it.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'after: no placement remains on a removed tile', count(*)
	FROM gameobjects AS g
	JOIN nudge_removals_v53 AS d
	  ON g.object_id = d.display_id
	 AND g.map       = d.map
	 AND g.x_pos     = d.x
	 AND g.y_pos     = d.y;

-- NOTHING ELSE MOVED. Every row that differs from the pre-flight snapshot is one this file resolved.
-- Deleted rows drop out of this join on their own and are accounted for by the guards above.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'after: every row that differs from the snapshot is a resolved move', count(*)
	FROM gameobjects AS g
	JOIN nudge_before_v53 AS b ON b.id = g.id
	LEFT JOIN nudge_resolved_v53 AS r ON r.id = g.id
	WHERE r.id IS NULL
	  AND (g.object_id <> b.object_id
	   OR  g.map       <> b.map
	   OR  g.x_pos     <> b.x_pos
	   OR  g.y_pos     <> b.y_pos);

-- Stated on its own because it is the promise the server cares about most: an UPDATE that touched
-- object_id or map would point a building at the wrong art, or move it to another town entirely.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'after: no object_id or map anywhere in the plane changed', count(*)
	FROM gameobjects AS g
	JOIN nudge_before_v53 AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map;

-- The join above only sees rows that exist on BOTH sides, so absence is checked from each end. A
-- snapshotted row may only be missing if a removal took it - anything else vanishing is a fault.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'after: every snapshotted row is still in the plane bar the removals', count(*)
	FROM nudge_before_v53 AS b
	LEFT JOIN gameobjects AS g ON g.id = b.id
	LEFT JOIN nudge_removals_resolved_v53 AS d ON d.id = b.id
	WHERE g.id IS NULL AND d.id IS NULL;

INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'after: no row appeared that the snapshot did not have', count(*)
	FROM gameobjects AS g
	LEFT JOIN nudge_before_v53 AS b ON b.id = g.id
	WHERE b.id IS NULL;

-- The id space is still the dense 1..1030 v46 closed. This is the guard that stops a removal quietly
-- taking the LAST placement of a display_id out of the world - see the header: emptying a cell means
-- a building has left the world, and that is a decision somebody makes deliberately, not something a
-- placement fix does on the way past.
INSERT INTO nudge_guard_v53 (stage, deviation)
	SELECT 'after: all 1030 store cells are still placed', count(DISTINCT object_id) - 1030
	FROM gameobjects;

-- Every guard held, so the scaffolding goes. Dropped in full - including the block - because the
-- file in the tree is the record of what moved and what was removed.
DROP TABLE nudge_resolved_v53;
DROP TABLE nudge_removals_resolved_v53;
DROP TABLE nudge_before_v53;
DROP TABLE nudge_guard_v53;
DROP TABLE nudge_map_bounds_v53;
DROP TABLE nudge_removals_v53;
DROP TABLE nudge_moves_v53;
