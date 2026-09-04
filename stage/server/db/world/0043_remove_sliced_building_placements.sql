-- release: 0.0.2-alpha
-- world.db schema v43: remove the sliced-building object placements from the gameobjects plane.
--
-- WHY THESE ROWS GO. Helbreath's town buildings were imported as hundreds of 32x32 strips - one
-- gameobjects row per cell - because the 1999 converter had no notion of a multi-tile object.
-- Every building is being rebuilt as a SINGLE whole object with its own art and pivot, so the
-- strips that stood in for them come out first. This is a deliberate teardown, not data loss:
-- the whole buildings return as new placements in a later migration.
--
-- WHAT GOES. Every placement whose object_id - which is the registry's minted display_id, not
-- the original sprite id (see src/tools/scripts/gen_gameobjects_seed.ps1) - belongs to one of
-- the 27 building sprites: the 24 the object registry categorises as "building" (370-387, 422,
-- 425-429), plus 242/243/244, one building standing in both towns that the registry mislabels
-- as "object". The shadow-table generator's override list already treats all 24 of that
-- building's cells as building tiles, so 242/243/244 is corroborated, not a guess.
--
-- That is 447 display_ids and exactly 2317 rows, on four maps:
--     elvine 1152, aresden 949, arefarm 108, elvfarm 108     (gameobjects 53041 -> 50724).
--
-- WHAT DOES NOT GO. Placements only. object_registry.json is untouched, no sprite frame is
-- removed, and nothing is renumbered. A display_id resolves to its art cell by arithmetic
-- (sheet = (id - 1) / 256, frame = (id - 1) % 256), so deleting a registry entry would shift
-- every id above it and silently corrupt all 50724 surviving placements. The registry is
-- append-only for exactly that reason; the vacated art stays in the archive, unreferenced.
--
-- The blocks below are the display_id ranges the registry minted for those 27 sprites. They are
-- not one contiguous span because the registry mints in sprite order and other objects
-- interleave; the ranges are listed as ranges so this file stays readable.
DELETE FROM gameobjects
WHERE (object_id BETWEEN 438 AND 525)		--  88 ids: sprites 382-385, 429
	OR (object_id BETWEEN 538 AND 557)		--  20 ids: sprite 426
	OR (object_id BETWEEN 570 AND 584)		--  15 ids: sprite 370
	OR (object_id BETWEEN 586 AND 587)		--   2 ids: sprite 371
	OR (object_id = 591)					--   1 id : sprite 371
	OR (object_id BETWEEN 594 AND 595)		--   2 ids: sprite 371
	OR (object_id BETWEEN 599 AND 602)		--   4 ids: sprite 371
	OR (object_id BETWEEN 605 AND 608)		--   4 ids: sprite 371
	OR (object_id BETWEEN 610 AND 611)		--   2 ids: sprite 371
	OR (object_id BETWEEN 613 AND 626)		--  14 ids: sprites 372, 373
	OR (object_id BETWEEN 628 AND 698)		--  71 ids: sprites 373, 378, 379, 427
	OR (object_id BETWEEN 700 AND 719)		--  20 ids: sprite 425
	OR (object_id = 731)					--   1 id : sprite 377
	OR (object_id BETWEEN 737 AND 811)		--  75 ids: sprites 376, 377, 380, 381, 386, 422
	OR (object_id BETWEEN 813 AND 815)		--   3 ids: sprites 377, 381
	OR (object_id BETWEEN 817 AND 823)		--   7 ids: sprite 381
	OR (object_id BETWEEN 825 AND 882)		--  58 ids: sprites 374, 377, 381, 387
	OR (object_id BETWEEN 884 AND 913)		--  30 ids: sprites 242-244, 375
	OR (object_id BETWEEN 915 AND 926)		--  12 ids: sprites 242-244
	OR (object_id BETWEEN 1115 AND 1132);	--  18 ids: sprite 428
