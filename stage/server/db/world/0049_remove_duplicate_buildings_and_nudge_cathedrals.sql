-- release: 0.0.2-alpha
-- world.db schema v49: delete the 10 building placements v46 over-placed, then move the two
-- surviving cathedrals 2 tiles north. Both corrections come from SEEING the rebuilt buildings
-- drawn in game, the same provenance as v47 and v48.
--
-- WHY THIS EXISTS. v46 placed the five held-back buildings by deriving their instances from the
-- old 32x32 object strips: cluster each building's strips spatially, one cluster per instance,
-- then anchor each cluster on its collision footprint. For three of the five cells that clustering
-- SPLIT ONE BUILDING IN TWO. Both halves then resolved to the same footprint - or to a footprint a
-- few tiles from it - so the building went into the plane twice. This file takes the second copy
-- back out.
--
-- v46's own comment flagged half of this: it noted that 1022 and 1023 arrived as exact co-located
-- pairs, the first exact duplicates in a plane that had none across its 50778 rows, and said in
-- as many words that "if the pairs turn out to be an artefact a later migration removes them by
-- name". They are, and this is that migration. What v46 could not see is that 1014 has the same
-- fault in a form no duplicate check would catch: its two halves landed on DIFFERENT tiles, so the
-- plane holds two cathedrals per town rather than one row written twice.
--
-- READ ALL 10 AS A DERIVATION ARTEFACT, NOT AS AUTHORED CONTENT BEING DISCARDED. Nobody ever
-- decided that Aresden should have two three-domed cathedrals. The clustering step invented the
-- second one, and deleting it restores what the 1999 data actually describes.
--
-- WHAT GOES, PART 1 - the split cathedrals. 1014 (obj242-243-244, the three-domed cathedral) has
-- two rows per town where the town has one building. The user viewed Aresden in game, saw the
-- pair, and gave the rule: the top one goes.
--
--     aresden   delete ( 86,144)   keep ( 95,161)
--     elvine    delete (195, 72)   keep (214, 89)
--
-- ARESDEN IS SEEN; ELVINE IS INFERRED. The Aresden row is a direct sighting, and independently it
-- is the art-rect fallback anchor v45/v47/v48 kept naming as suspect - two unrelated reasons point
-- at the same row. Elvine has NOT been looked at. It is deleted by symmetry: same cell, the same
-- pair spacing (+19,+17 between the two rows in both towns), and the same upper/lower relation. If
-- the symmetry argument is wrong, this is one row to put back with an INSERT.
--
-- WHAT GOES, PART 2 - the 8 exact duplicates. 1022 (obj384-385) carries 12 rows over 6 tiles and
-- 1023 (obj386-387) carries 4 over 2, every one of them a co-located pair. One of each pair goes:
--
--     1022   arefarm ( 38, 84)   aresden (221,128)   aresden (106,178)
--            elvfarm ( 70,191)   elvine  (201,123)   elvine  ( 91,170)
--     1023   aresden ( 49,112)   elvine  (174, 71)
--
-- THE DISCRIMINATOR, because the two rows of a pair are indistinguishable by value: the row with
-- the LOWEST id in each group survives. id is gameobjects' INTEGER PRIMARY KEY - a rowid alias -
-- so this is a function of the table's own state, not of an assumption about how the rows got
-- there, and it picks the same row every time it is evaluated. (As it happens the pairs hold
-- consecutive ids because v46 wrote them in one VALUES list, so the survivor is also the
-- first-written of each pair - but the rule does not depend on that being true.)
--
-- WHAT MOVES, AFTERWARDS - the two cathedrals that are left, 2 tiles north:
--
--     1014  aresden  ( 95,161) -> ( 95,159)
--     1014  elvine   (214, 89) -> (214, 87)
--
-- ORDER MATTERS, which is why one file does both. Delete first: with the phantoms gone 1014 is
-- exactly two rows, so the nudge's guards can assert "one placement per town, at this tile" and
-- mean it. Run the nudge first and 1014 is still four rows, and every count around it is
-- ambiguous.
--
-- WHERE THE 2 COMES FROM. By eye, like v47's and v48's 5s. The user looked at the surviving
-- cathedral and called it high by two. Do not go looking for the formula; there isn't one. Note
-- that this is a SMALL correction on a COLLISION anchor, unlike the city halls' 10 tiles on an
-- art-rect fallback - the derivation was close, it just was not exact.
--
-- WHAT IS NOT TOUCHED. Two art-rect fallback placements remain, and v48's standing guess of 10
-- tiles south still applies to them if somebody stands in front of one and finds it sitting high:
--     1016  obj372-373  elvine   (267,163)   from v45
--     1018  obj376-377  aresden  (270,106)   from v46
-- 1018's three rows per town are NOT a split-cluster pair - they sit 20+ tiles apart and describe
-- three separate buildings - so nothing here applies to them.
--
-- WHAT CHANGES IN TOTAL. 10 DELETEs then 2 UPDATEs. The plane walks 50806 -> 50796 and stays
-- there; the id space stays a dense 1..1030, because every one of the three cells keeps at least
-- one placement (1014 keeps 2, 1022 keeps 6, 1023 keeps 2); no object_id, map or x_pos anywhere
-- changes; and the other 50794 rows are untouched.
--
-- AND IT CHECKS ITSELF, at both stages. A row count alone is worthless here for the same reason it
-- was in v47: this file both removes rows AND moves rows, so 50796 could be reached by deleting
-- the wrong 10, and two rows could move to the wrong tiles with every count still balancing. So
-- the whole plane is snapshotted before anything happens and diffed twice - once after the delete
-- (exactly 10 snapshotted rows gone, they are these 10, no surviving row changed a single field)
-- and once after the nudge (the same 10 gone, exactly 2 surviving rows differ, in y_pos alone, by
-- exactly -2, and they are the cathedrals). The guard table's only meaningful column is a SIGNED
-- deviation constrained to zero, so a short result aborts as loudly as a long one, and the runner
-- wraps a migration file in a single transaction - a failed CHECK rolls the whole file back and
-- the server refuses to start rather than running on a half-corrected world.
--
-- THE DUPLICATE COUNT IS ASSERTED TO REACH ZERO. The plane held no exact duplicate
-- (object_id, map, x_pos, y_pos) at all across its 50778 rows before v46; v46 introduced 8. This
-- file asserts 8 before and 0 after, plane-wide - not just on 1022 and 1023 - so "the plane is
-- back to having none" is a measurement rather than a claim about the rows this file happened to
-- look at.
--
-- IT ALSO REFUSES TO RUN TWICE. Every row it deletes and every row it moves is asserted PRESENT,
-- at its expected tile, before anything happens, and the destination tiles are asserted EMPTY.
-- Applied a second time - or to a database somebody has already corrected by other means - the
-- before-guards fail and the file rolls back, instead of deleting the survivors or shifting the
-- cathedrals another 2 tiles. Belt and braces: the UPDATEs carry the old coordinates in the WHERE
-- and the new ones as ABSOLUTE values in the SET, never y_pos - 2, so even reached without the
-- guard they cannot compound.

-- The assertion table. Every row must be zero; a deviation is signed, so a miss in either
-- direction takes the migration down with it.
CREATE TABLE gameobjects_dedupe_guard_v49 (
	stage     TEXT NOT NULL,
	deviation INTEGER NOT NULL CHECK (deviation = 0)
);

-- The snapshot both diffs are taken against. Declared column for column rather than created from
-- a SELECT, so map keeps its NOCASE collation and the comparisons below mean the same thing on
-- both sides. id pairs each snapshotted row with the row it came from, so a vanished or invented
-- row cannot hide inside a matching count.
CREATE TABLE gameobjects_dedupe_before_v49 (
	id        INTEGER PRIMARY KEY,
	object_id INTEGER NOT NULL,
	map       TEXT NOT NULL COLLATE NOCASE,
	x_pos     INTEGER NOT NULL,
	y_pos     INTEGER NOT NULL
);

INSERT INTO gameobjects_dedupe_before_v49 (id, object_id, map, x_pos, y_pos)
	SELECT id, object_id, map, x_pos, y_pos
	FROM gameobjects;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: the plane is the 50806 rows v46 left', count(*) - 50806
	FROM gameobjects;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: the snapshot took every one of them', count(*) - 50806
	FROM gameobjects_dedupe_before_v49;

-- The three affected cells carry exactly the placements v46 gave them. These are the
-- re-application guard for the delete: run this file against an already-corrected database and
-- they read -2, -6 and -2.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: 1014 obj242-243-244 carries 4 placements', count(*) - 4
	FROM gameobjects WHERE object_id = 1014;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: 1022 obj384-385 carries 12 placements', count(*) - 12
	FROM gameobjects WHERE object_id = 1022;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: 1023 obj386-387 carries 4 placements', count(*) - 4
	FROM gameobjects WHERE object_id = 1023;

-- Each of the four 1014 rows is at the tile v46 gave it, and there is exactly one of each. Named
-- tile by tile, because "1014 carries 4" cannot tell a split pair from four unrelated rows.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: the 4 cathedral rows sit on their 4 v46 tiles, one each', count(*) - 4
	FROM gameobjects
	WHERE object_id = 1014
	  AND ((map = 'aresden' AND x_pos =  95 AND y_pos = 161)
	    OR (map = 'aresden' AND x_pos =  86 AND y_pos = 144)
	    OR (map = 'elvine'  AND x_pos = 214 AND y_pos =  89)
	    OR (map = 'elvine'  AND x_pos = 195 AND y_pos =  72));

-- The plane holds 8 exact duplicate groups and no more, and every one of them is on 1022 or 1023.
-- The second assertion is what licenses the scoped DELETE below: it proves the scope is not
-- hiding a duplicate somewhere else in the plane that this file would leave behind.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: the plane holds 8 exact duplicate tiles', count(*) - 8
	FROM (SELECT object_id, map, x_pos, y_pos
	      FROM gameobjects
	      GROUP BY object_id, map, x_pos, y_pos
	      HAVING count(*) > 1);

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: none of them is outside 1022 and 1023', count(*)
	FROM (SELECT object_id, map, x_pos, y_pos
	      FROM gameobjects
	      GROUP BY object_id, map, x_pos, y_pos
	      HAVING count(*) > 1)
	WHERE object_id NOT IN (1022, 1023);

-- ...and none of them is a triple, so "keep one of each pair" removes exactly 8 rows.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: every duplicate tile carries exactly 2 rows', count(*) - 8
	FROM (SELECT object_id, map, x_pos, y_pos
	      FROM gameobjects
	      GROUP BY object_id, map, x_pos, y_pos
	      HAVING count(*) = 2);

-- The 8 duplicate tiles by name, so a group that moved is not silently accepted by the counts.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: the 8 duplicate tiles are the ones v46 named', count(*) - 8
	FROM (SELECT object_id, map, x_pos, y_pos
	      FROM gameobjects
	      GROUP BY object_id, map, x_pos, y_pos
	      HAVING count(*) > 1)
	WHERE (object_id = 1022 AND map = 'arefarm' AND x_pos =  38 AND y_pos =  84)
	   OR (object_id = 1022 AND map = 'aresden' AND x_pos = 221 AND y_pos = 128)
	   OR (object_id = 1022 AND map = 'aresden' AND x_pos = 106 AND y_pos = 178)
	   OR (object_id = 1022 AND map = 'elvfarm' AND x_pos =  70 AND y_pos = 191)
	   OR (object_id = 1022 AND map = 'elvine'  AND x_pos = 201 AND y_pos = 123)
	   OR (object_id = 1022 AND map = 'elvine'  AND x_pos =  91 AND y_pos = 170)
	   OR (object_id = 1023 AND map = 'aresden' AND x_pos =  49 AND y_pos = 112)
	   OR (object_id = 1023 AND map = 'elvine'  AND x_pos = 174 AND y_pos =  71);

-- The nudged tiles are asserted EMPTY of 1014 beforehand, so every "after" reading below is
-- attributable: a cathedral standing at the new y when this file finishes was put there by this
-- file.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: neither surviving cathedral has been nudged already', count(*)
	FROM gameobjects
	WHERE object_id = 1014
	  AND ((map = 'aresden' AND x_pos =  95 AND y_pos = 159)
	    OR (map = 'elvine'  AND x_pos = 214 AND y_pos =  87));

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'before: all 1030 store cells are placed', count(DISTINCT object_id) - 1030
	FROM gameobjects;

-- PART 1a. The two cathedral phantoms, deleted by name. Aresden is the sighting; Elvine is the
-- symmetry argument.
DELETE FROM gameobjects
WHERE object_id = 1014 AND map = 'aresden' AND x_pos = 86 AND y_pos = 144;

DELETE FROM gameobjects
WHERE object_id = 1014 AND map = 'elvine' AND x_pos = 195 AND y_pos = 72;

-- PART 1b. The 8 surplus duplicate rows. The ids to remove are worked out into their own table
-- FIRST and then deleted by id, rather than being computed inside the DELETE: a correlated
-- subquery over the very table being deleted from asks the reader to reason about what the
-- statement sees mid-scan, and the intermediate is something the guards can count before a single
-- row is destroyed.
CREATE TABLE gameobjects_dedupe_surplus_v49 (
	id INTEGER PRIMARY KEY
);

INSERT INTO gameobjects_dedupe_surplus_v49 (id)
	SELECT id
	FROM gameobjects
	WHERE object_id IN (1022, 1023)
	  AND id NOT IN (SELECT min(id)
	                 FROM gameobjects
	                 WHERE object_id IN (1022, 1023)
	                 GROUP BY object_id, map, x_pos, y_pos);

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'delete: 8 rows are surplus, one per duplicate tile', count(*) - 8
	FROM gameobjects_dedupe_surplus_v49;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'delete: 6 of them are 1022 and 2 are 1023', count(*) - 6
	FROM gameobjects_dedupe_surplus_v49 AS s
	JOIN gameobjects AS g ON g.id = s.id
	WHERE g.object_id = 1022;

-- Every surplus row is genuinely a second copy: it has a twin still standing on its exact tile
-- with a lower id. Without this the table above could name any 8 rows and the count would pass.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'delete: each surplus row has a lower-id twin on its own tile', count(*) - 8
	FROM gameobjects_dedupe_surplus_v49 AS s
	JOIN gameobjects AS g ON g.id = s.id
	WHERE EXISTS (SELECT 1 FROM gameobjects AS k
	              WHERE k.object_id = g.object_id
	                AND k.map       = g.map
	                AND k.x_pos     = g.x_pos
	                AND k.y_pos     = g.y_pos
	                AND k.id        < g.id);

DELETE FROM gameobjects
WHERE id IN (SELECT id FROM gameobjects_dedupe_surplus_v49);

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: the plane is 50796 rows', count(*) - 50796
	FROM gameobjects;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: 1014 is down to 2 placements, one per town', count(*) - 2
	FROM gameobjects WHERE object_id = 1014;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: 1022 is down to 6 placements', count(*) - 6
	FROM gameobjects WHERE object_id = 1022;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: 1023 is down to 2 placements', count(*) - 2
	FROM gameobjects WHERE object_id = 1023;

-- The survivors stand on the right tiles, not merely in the right number. 1022's 6 rows are on 6
-- distinct tiles and 1023's 2 on 2, which is the same statement as "no pair survived" counted
-- from the other end.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: 1022 sits on 6 distinct tiles', count(*) - 6
	FROM (SELECT DISTINCT map, x_pos, y_pos FROM gameobjects WHERE object_id = 1022);

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: 1023 sits on 2 distinct tiles', count(*) - 2
	FROM (SELECT DISTINCT map, x_pos, y_pos FROM gameobjects WHERE object_id = 1023);

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: the surviving cathedrals are the LOWER of each pair', count(*) - 2
	FROM gameobjects
	WHERE object_id = 1014
	  AND ((map = 'aresden' AND x_pos =  95 AND y_pos = 161)
	    OR (map = 'elvine'  AND x_pos = 214 AND y_pos =  89));

-- THE POINT OF THE WHOLE EXERCISE, stated plane-wide rather than over the three ids this file
-- touched: the exact-duplicate plane is back to the zero it held for its first 50778 rows.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: no exact duplicate tile is left anywhere in the plane', count(*)
	FROM (SELECT object_id, map, x_pos, y_pos
	      FROM gameobjects
	      GROUP BY object_id, map, x_pos, y_pos
	      HAVING count(*) > 1);

-- The first diff. Exactly 10 snapshotted rows are gone, they are the 10 this file named, nothing
-- appeared, and NOT ONE surviving row changed a single field - the nudge has not happened yet.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: exactly 10 snapshotted rows are gone', count(*) - 10
	FROM gameobjects_dedupe_before_v49 AS b
	LEFT JOIN gameobjects AS g ON g.id = b.id
	WHERE g.id IS NULL;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: those 10 are the 2 phantoms and the 8 surplus rows', count(*) - 10
	FROM gameobjects_dedupe_before_v49 AS b
	LEFT JOIN gameobjects AS g ON g.id = b.id
	WHERE g.id IS NULL
	  AND ((b.object_id = 1014 AND b.map = 'aresden' AND b.x_pos =  86 AND b.y_pos = 144)
	    OR (b.object_id = 1014 AND b.map = 'elvine'  AND b.x_pos = 195 AND b.y_pos =  72)
	    OR b.id IN (SELECT id FROM gameobjects_dedupe_surplus_v49));

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: no row appeared that the snapshot did not have', count(*)
	FROM gameobjects AS g
	LEFT JOIN gameobjects_dedupe_before_v49 AS b ON b.id = g.id
	WHERE b.id IS NULL;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: not one surviving row differs from the snapshot yet', count(*)
	FROM gameobjects AS g
	JOIN gameobjects_dedupe_before_v49 AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map
	   OR g.x_pos     <> b.x_pos
	   OR g.y_pos     <> b.y_pos;

-- Deleting 10 rows must not unplace a cell. All three keep placements, so the id space stays as
-- dense as v46 made it.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'mid: all 1030 store cells are still placed', count(DISTINCT object_id) - 1030
	FROM gameobjects;

-- PART 2. The nudge, on exactly two rows. Old tile in the WHERE, new tile as an absolute in the
-- SET, so this cannot compound if it is ever reached without its guard.
UPDATE gameobjects
SET y_pos = 159						-- 161 - 2, the aresden cathedral up onto its plot
WHERE object_id = 1014 AND map = 'aresden' AND x_pos = 95 AND y_pos = 161;

UPDATE gameobjects
SET y_pos = 87						-- 89 - 2, the elvine cathedral up onto its plot
WHERE object_id = 1014 AND map = 'elvine' AND x_pos = 214 AND y_pos = 89;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: the plane is still 50796 rows', count(*) - 50796
	FROM gameobjects;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: 1014 is one placement at aresden (95,159)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1014 AND map = 'aresden' AND x_pos = 95 AND y_pos = 159;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: 1014 is one placement at elvine (214,87)', count(*) - 1
	FROM gameobjects
	WHERE object_id = 1014 AND map = 'elvine' AND x_pos = 214 AND y_pos = 87;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: 1014 carries those two placements and no more', count(*) - 2
	FROM gameobjects WHERE object_id = 1014;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: neither cathedral is left behind at its v46 tile', count(*)
	FROM gameobjects
	WHERE object_id = 1014
	  AND ((map = 'aresden' AND x_pos =  95 AND y_pos = 161)
	    OR (map = 'elvine'  AND x_pos = 214 AND y_pos =  89));

-- The second diff, against the SAME snapshot. This is the guard that makes "and nothing else
-- moved" a measurement instead of a claim.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: exactly 2 surviving rows differ from the snapshot', count(*) - 2
	FROM gameobjects AS g
	JOIN gameobjects_dedupe_before_v49 AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map
	   OR g.x_pos     <> b.x_pos
	   OR g.y_pos     <> b.y_pos;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: those 2 are the cathedrals, y-2 and nothing else about them', count(*) - 2
	FROM gameobjects AS g
	JOIN gameobjects_dedupe_before_v49 AS b ON b.id = g.id
	WHERE g.object_id = b.object_id
	  AND g.map       = b.map
	  AND g.x_pos     = b.x_pos
	  AND g.y_pos     = b.y_pos - 2
	  AND g.object_id = 1014
	  AND ((g.map = 'aresden' AND g.x_pos =  95 AND g.y_pos = 159)
	    OR (g.map = 'elvine'  AND g.x_pos = 214 AND g.y_pos =  87));

-- Stated on its own because it is the promise the server cares about most: an UPDATE that touched
-- x_pos or object_id would point a building at the wrong column, or at the wrong art entirely.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: no object_id, map or x_pos anywhere in the plane changed', count(*)
	FROM gameobjects AS g
	JOIN gameobjects_dedupe_before_v49 AS b ON b.id = g.id
	WHERE g.object_id <> b.object_id
	   OR g.map       <> b.map
	   OR g.x_pos     <> b.x_pos;

-- The join above only sees rows that exist on BOTH sides, so absence is re-checked from each end
-- after the nudge as well: the delete stage must still account for every missing row, and the
-- UPDATEs must not have conjured one.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: still exactly 10 snapshotted rows gone, no more', count(*) - 10
	FROM gameobjects_dedupe_before_v49 AS b
	LEFT JOIN gameobjects AS g ON g.id = b.id
	WHERE g.id IS NULL;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: no row appeared that the snapshot did not have', count(*)
	FROM gameobjects AS g
	LEFT JOIN gameobjects_dedupe_before_v49 AS b ON b.id = g.id
	WHERE b.id IS NULL;

-- Re-asserted after the move, because a nudge onto an occupied tile would put the plane straight
-- back into the state this file exists to clear.
INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: the plane still holds no exact duplicate tile', count(*)
	FROM (SELECT object_id, map, x_pos, y_pos
	      FROM gameobjects
	      GROUP BY object_id, map, x_pos, y_pos
	      HAVING count(*) > 1);

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: all 1030 store cells are still placed', count(DISTINCT object_id) - 1030
	FROM gameobjects;

INSERT INTO gameobjects_dedupe_guard_v49 (stage, deviation)
	SELECT 'after: nothing sits outside the 1..1030 id space', count(*)
	FROM gameobjects
	WHERE object_id < 1 OR object_id > 1030;

-- Every guard held, so the scaffolding goes. The migration is its own record.
DROP TABLE gameobjects_dedupe_surplus_v49;
DROP TABLE gameobjects_dedupe_before_v49;
DROP TABLE gameobjects_dedupe_guard_v49;
