-- release: 0.0.2-alpha
-- world.db schema v54: THE re-runnable anchor-move file, for the depth-sorting pass. It moves listed
-- placements to ABSOLUTE target tiles from one edited block, and it is designed to be edited and
-- applied again.
--
-- READ THIS BEFORE TOUCHING IT. Like the file v53 used to be, this deliberately breaks the
-- append-only rule that governs every other migration in this tree
-- (claude_docs/versioning/database_versioning.md). That is not an oversight and it is not a licence
-- to do the same elsewhere: it is a decision the user took for a by-eye authoring loop, in these
-- words - "We can collapse the little nudges into a single migration just keep resetting the version
-- until it's where we want." v53 shows how it ends: when the tuning stops, the block is replaced by
-- an ordinary append-only file holding the settled positions.
--
-- WHY THE ANCHORS MOVE AT ALL, given v53 just settled them. The draw order is one integer per
-- drawable, tile_y * 4096 + tile_x taken from the ANCHOR tile (src/client/in_game_screen.cpp,
-- depth_tile_stride). The buildings are drawn from a CENTRED pivot, so their anchor sits in the
-- middle of the art while depth sorting needs the FRONT edge - a character standing a row south of
-- the anchor is still deep inside the building and draws on its roof. Moving the anchor SOUTH moves
-- the sort key onto the front of the building.
--
-- THE PIVOT PAYS FOR THE MOVE. The client blits at anchor + pivot and a tile is 32 px, so moving an
-- anchor N tiles south and subtracting 32*N from that frame's pivotY leaves the building drawn on
-- exactly the same pixels while its sort key moves N rows. The two halves are ONE change: the pivot
-- lives in stage/client/data/tiles.hba (sprites/objects/<(id-1)/256>, frame (id-1)%256) and the
-- anchor lives here, and applying either alone moves the building on screen by 32*N pixels. Every
-- row below therefore records the pivotY it was paired with, so a mismatch is visible in the file
-- rather than only in the game.
--
-- HOW A TARGET IDENTIFIES A PLACEMENT. Absolute destinations, not deltas, because a re-runnable file
-- must be idempotent: applied twice with an unchanged block the row is already on its target and
-- nothing moves, and applied after an edited target it lands on the new tile rather than walking a
-- further N tiles from wherever it got to. Since display_id + map is not unique, a target picks out
-- the single placement of that display_id on that map within nudge_radius_v54 tiles of it
-- (Chebyshev). That is stable across re-runs - after a run the row sits ON the target, so it is
-- still the nearest thing to it. If a target resolves to two placements or to none, the guards read
-- non-zero and the migration aborts; it never guesses. The radius is a value in the block because
-- widening it is a decision - and note this loop moves anchors FURTHER than the v53 placement loop
-- did, so a move of more than 4 tiles needs the radius raised before it will resolve.
--
-- WHAT IT CHECKS. A row count cannot see a coordinate change, so:
--
--   - every target names a registered map, with bounds on record, and lands inside them;
--   - every target resolves to exactly one placement, and no two targets to the same row;
--   - the plane keeps exactly the row count it started with - this file never adds or deletes;
--   - no object_id and no map anywhere changed;
--   - the id space is the dense 1..1030 v46 closed, before and after;
--   - every targeted row ends the file sitting EXACTLY on its target tile;
--   - and nothing else moved: every row that differs from the pre-flight snapshot is one of the
--     resolved targets. Stated as a subset rather than as a count, because on a re-run with an
--     unchanged target the correct number of moved rows is zero.
--
-- The guard table's only meaningful column is a SIGNED deviation constrained to zero, and the runner
-- wraps a migration file in a single transaction - a failed CHECK rolls the whole file back and the
-- server refuses to start rather than running on a half-corrected world.
--
-- ON COST. Flat guards only: plain aggregates over the table and id-keyed joins against the
-- snapshot. NOT one correlated subquery over gameobjects - that is the shape v49 hit, where a single
-- correlated EXISTS inside a join ran once per row and took the migration from 0.05s to 12s.


-- ###########################################################################################
-- ###  EDIT HERE - and nowhere else in this file. Everything below the closing banner is   ###
-- ###  machinery that reads this block.                                                    ###
-- ###########################################################################################

-- THE TARGETS. One row per placement being moved, giving the tile it must END UP ON. Nothing here
-- says where it is now. The pivot_y column is a RECORD of the archive value this anchor is paired
-- with, not something the migration applies - the pivot lives in tiles.hba and is set with the
-- Workbench. Keep the two in step: anchor south by N tiles, pivotY down by 32*N.
CREATE TABLE nudge_targets_v54 (
	display_id INTEGER NOT NULL,		-- gameobjects.object_id, the registry display id
	map        TEXT    NOT NULL COLLATE NOCASE,
	x          INTEGER NOT NULL,		-- absolute destination tile
	y          INTEGER NOT NULL,
	pivot_y    INTEGER NOT NULL,		-- the tiles.hba pivotY this anchor is paired with
	UNIQUE (display_id, map, x, y)
);

INSERT INTO nudge_targets_v54 (display_id, map, x, y, pivot_y) VALUES
	(1024, 'elvine',  137, 119, -594),		-- Elvine cathedral, the first of the depth-sort pass. v53
											-- settled it at (137,116) with pivotY -498; +3 tiles south
											-- and -96 px pays for it exactly. Called from (130,117),
											-- standing on its roof.
	(1025, 'aresden', 137, 115, -594);		-- the Aresden cathedral, 1024's exact twin: same 801x1042
											-- frame, same -498 pivot, same +3 / -96. From (137,112).

-- id1014, the domed tower, was moved +4 / -128 here and has been REVERTED - both placements and the
-- frame 245 pivotY are back at v53's (214,87) / (95,159) / -632. It is the building that proved a
-- single sort point cannot serve a concave sprite: two sightings on the SAME row 88, at elvine
-- (203,88) on the west wall wanting BEHIND and (218,88) in the east courtyard wanting IN FRONT. No
-- anchor row satisfies both, so the move only traded one wrong case for another. It is being handled
-- in the map instead, by making the tiles that sort wrongly unwalkable. See design/bugs/0003 and the
-- draw-order discussion for the per-column profile that would fix it properly.

-- MAP BOUNDS, so a fat-fingered target cannot name a tile outside the world. Width and height are
-- the .map header values (stage/shared/maps/<map>.map); a tile is valid at 0..width-1 / 0..height-1.
-- Only add a row here if a target names a map that is not already listed - a missing entry aborts
-- the migration rather than skipping the check.
CREATE TABLE nudge_map_bounds_v54 (
	map    TEXT NOT NULL PRIMARY KEY COLLATE NOCASE,
	width  INTEGER NOT NULL,
	height INTEGER NOT NULL
);

INSERT INTO nudge_map_bounds_v54 (map, width, height) VALUES
	('aresden', 300, 300),
	('elvine',  300, 300),
	('arefarm', 250, 250),		-- the farms are 250x250, not 300x300 - read from the .map headers
	('elvfarm', 250, 250);

-- HOW FAR FROM ITS TARGET a placement may sit and still be the one that target means. This loop
-- moves anchors several tiles at a time, so raise this before attempting a move longer than it - an
-- unreachable target aborts rather than guessing.
CREATE TABLE nudge_radius_v54 (
	tiles INTEGER NOT NULL
);

INSERT INTO nudge_radius_v54 (tiles) VALUES (4);

-- ###########################################################################################
-- ###  END EDIT HERE                                                                       ###
-- ###########################################################################################


CREATE TABLE nudge_guard_v54 (
	stage     TEXT NOT NULL,
	deviation INTEGER NOT NULL CHECK (deviation = 0)
);

-- The snapshot the diff is taken against. Declared column for column rather than created from a
-- SELECT, so map keeps its NOCASE collation and the comparison below means the same thing on both
-- sides. id is gameobjects' INTEGER PRIMARY KEY - a rowid alias - so it pairs each snapshotted row
-- with the row it came from, and a vanished or invented row cannot hide inside a matching count.
CREATE TABLE nudge_before_v54 (
	id        INTEGER PRIMARY KEY,
	object_id INTEGER NOT NULL,
	map       TEXT NOT NULL COLLATE NOCASE,
	x_pos     INTEGER NOT NULL,
	y_pos     INTEGER NOT NULL
);

INSERT INTO nudge_before_v54 (id, object_id, map, x_pos, y_pos)
	SELECT id, object_id, map, x_pos, y_pos
	FROM gameobjects;

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'before: the snapshot took every row in the plane',
	       (SELECT count(*) FROM nudge_before_v54) - (SELECT count(*) FROM gameobjects);

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'before: the id space is the dense 1..1030 v46 closed',
	       count(DISTINCT object_id) - 1030
	FROM gameobjects;

-- A file that resolves nothing would otherwise pass every guard below in silence.
INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'before: the edit region names at least one placement',
	       CASE WHEN (SELECT count(*) FROM nudge_targets_v54) >= 1 THEN 0 ELSE -1 END;

-- Exactly one radius, because the join below cross-joins it and two rows would silently double every
-- resolution.
INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'before: exactly one nudge radius is declared', count(*) - 1
	FROM nudge_radius_v54;

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'before: every target names a registered map', count(*)
	FROM nudge_targets_v54 AS t
	LEFT JOIN maps AS m ON m.internal_name = t.map
	WHERE m.id IS NULL;

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'before: every target map has bounds on record', count(*)
	FROM nudge_targets_v54 AS t
	LEFT JOIN nudge_map_bounds_v54 AS b ON b.map = t.map
	WHERE b.map IS NULL;

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'before: every target tile is inside its map', count(*)
	FROM nudge_targets_v54 AS t
	JOIN nudge_map_bounds_v54 AS b ON b.map = t.map
	WHERE t.x < 0 OR t.x >= b.width
	   OR t.y < 0 OR t.y >= b.height;

-- THE RESOLUTION. One pass over the plane, joined to the block and the radius; the block is the
-- indexed side, so adding targets does not add passes over gameobjects.
CREATE TABLE nudge_resolved_v54 (
	target_key TEXT    NOT NULL,		-- which block line this came from, for the guards
	id         INTEGER NOT NULL,		-- gameobjects.id of the placement being moved
	to_x       INTEGER NOT NULL,
	to_y       INTEGER NOT NULL
);

INSERT INTO nudge_resolved_v54 (target_key, id, to_x, to_y)
	SELECT t.display_id || '@' || t.map || '(' || t.x || ',' || t.y || ')', g.id, t.x, t.y
	FROM nudge_targets_v54 AS t
	CROSS JOIN nudge_radius_v54 AS r
	JOIN gameobjects AS g
	  ON g.object_id = t.display_id
	 AND g.map       = t.map
	 AND abs(g.x_pos - t.x) <= r.tiles
	 AND abs(g.y_pos - t.y) <= r.tiles;

-- Exactly one placement per target. A short count is a target nothing lies near - most likely a move
-- longer than the radius, so raise it - and a long one is an ambiguous target that must not guess.
INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'before: every target resolved to a placement',
	       (SELECT count(*) FROM nudge_resolved_v54) - (SELECT count(*) FROM nudge_targets_v54);

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'before: no target resolved to more than one placement',
	       count(*) - count(DISTINCT target_key)
	FROM nudge_resolved_v54;

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'before: no two targets name the same placement',
	       count(*) - count(DISTINCT id)
	FROM nudge_resolved_v54;

UPDATE gameobjects
SET x_pos = (SELECT r.to_x FROM nudge_resolved_v54 AS r WHERE r.id = gameobjects.id),
    y_pos = (SELECT r.to_y FROM nudge_resolved_v54 AS r WHERE r.id = gameobjects.id)
WHERE id IN (SELECT id FROM nudge_resolved_v54);

-- This file only ever moves rows, so the count is untouched in both directions.
INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'after: the plane still holds every row it started with',
	       (SELECT count(*) FROM gameobjects) - (SELECT count(*) FROM nudge_before_v54);

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'after: every targeted placement sits on its target tile', count(*)
	FROM nudge_resolved_v54 AS r
	JOIN gameobjects AS g ON g.id = r.id
	WHERE g.x_pos <> r.to_x OR g.y_pos <> r.to_y;

-- NOTHING ELSE MOVED, stated as a subset rather than as a count. On a re-run with an unchanged target
-- the right number of moved rows is zero, so "exactly N differ" would be wrong half the time.
INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'after: every row that differs from the snapshot is a resolved target', count(*)
	FROM gameobjects AS g
	JOIN nudge_before_v54 AS b ON b.id = g.id
	LEFT JOIN nudge_resolved_v54 AS r ON r.id = g.id
	WHERE r.id IS NULL
	  AND (g.object_id <> b.object_id
	   OR  g.map       <> b.map
	   OR  g.x_pos     <> b.x_pos
	   OR  g.y_pos     <> b.y_pos);

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'after: no object_id or map anywhere in the plane changed', count(*)
	FROM gameobjects AS g
	JOIN nudge_before_v54 AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map;

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'after: every snapshotted row is still in the plane', count(*)
	FROM nudge_before_v54 AS b
	LEFT JOIN gameobjects AS g ON g.id = b.id
	WHERE g.id IS NULL;

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'after: no row appeared that the snapshot did not have', count(*)
	FROM gameobjects AS g
	LEFT JOIN nudge_before_v54 AS b ON b.id = g.id
	WHERE b.id IS NULL;

INSERT INTO nudge_guard_v54 (stage, deviation)
	SELECT 'after: all 1030 store cells are still placed', count(DISTINCT object_id) - 1030
	FROM gameobjects;

-- Every guard held, so the scaffolding goes - including the edit block, because the file in the tree
-- is the record of what the targets were and a leftover table would go stale on the next edit.
DROP TABLE nudge_resolved_v54;
DROP TABLE nudge_before_v54;
DROP TABLE nudge_guard_v54;
DROP TABLE nudge_radius_v54;
DROP TABLE nudge_map_bounds_v54;
DROP TABLE nudge_targets_v54;
