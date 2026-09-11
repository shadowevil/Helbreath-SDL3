-- release: 0.1.1-alpha
-- world.db schema v60: the spell catalog is reseeded onto AUTO-INCREMENT ids. `spells.id` stops being a
-- number anyone chooses and becomes whatever SQLite's rowid allocator hands out.
--
-- WHY. User, 2026-09-06: "Spells do not have to match the original ID - the ID is literally just a
-- primary key to iterate over the spells now and easily reference when a list is presented", and "We
-- should also reseed the spells table to rely on auto-increment of the ID" (design/plans/spells.md 4.40).
--
-- Hand-assigned ids existed for exactly one reason: 0055 declared the id to BE the 1999 magic number
-- ("the 1999 magic number: 91 is Blizzard forever") so a seeded row could be traced back to Magic.cfg.
-- That tie is now dropped, and with it dropped the hand-assigned ids are a liability rather than
-- provenance - two seeding agents can pick the same integer, and every new wave has to go hunting for a
-- free one. The 1999 number is still WRITTEN DOWN, in each seed migration's header where it belongs; it
-- is simply not an identifier, and nothing joins on it.
--
-- IT ALSO RETIRES THE id-0 PROBLEM PERMANENTLY, which is the half worth keeping. The client reserves
-- spell_id 0 to mean "no server spell behind this row" (client/spell_book_dialog.h:63) and silently drops
-- BOTH the arm and the release for it, so a spell seeded at 0 would appear in the book, be learnable,
-- satisfy every server gate and then send nothing - no error, no log, no cast. 0059 worked around that by
-- parking Magic Missile at 1000 and declaring everything above 1000 a reserved block to maintain. Under
-- auto-increment the workaround is unnecessary and the block is retired: rowid allocation starts at 1, and
-- the dense rank this migration computes is a COUNT over a non-empty prefix, so neither path can ever
-- produce 0. Magic Missile gives 1000 back and becomes an ordinary row.
--
-- 0059's "ids >= 1000 ARE THEREFORE THE RESERVED BLOCK" paragraph is now historical. It is append-only and
-- already applied, so it stays as written; this file is the correction, exactly as 4.40 says.
--
-- ---------------------------------------------------------------------------------------------------
-- EVERY READER OF `spells.id` WAS ENUMERATED BEFORE THIS WAS WRITTEN, because a renumber is only safe if
-- nothing has stored the old number somewhere it will outlive this migration. What the sweep found:
--
--   player.db character_spells      keys on internal_spell_name and has NO id column at all (0012, and
--                                   spells.md 4.13). A learned spell survives a renumber untouched. This
--                                   is the one join that would have made the reseed impossible, and it
--                                   was designed out a migration before the catalog even existed.
--   FOREIGN KEYS                    none. `spells.outcome_set_id` points OUT to spell_outcome_sets;
--                                   grep over all three database trees finds no REFERENCES spells(id)
--                                   anywhere, in any database. Nothing points back.
--   server/spell_service.cpp        SELECTs the whole table and keys its in-memory map by whatever id the
--                                   row carries. Rebuilt from world.db at every boot; holds nothing over.
--   shared/net/cache_service.cpp    projects the id into spell_cache_row and HASHES the resulting blob.
--                                   A renumber changes the bytes, so the hash changes, so the client is
--                                   pushed the new blob at its next handshake. Self-correcting by design.
--   client/content_cache            keys m_spells by id, from those bytes, and re-hashes what it stored
--                                   rather than re-deriving it. It persists the BLOB, never a bare id, so
--                                   a stale on-disk cache is replaced whole and cannot half-update.
--   the wire (spell_arm_request /   carries the id, and both ends resolve it against the cache that was
--   spell_release_request /         just synced. A live session spans no renumber - the world server has
--   spell_learned / cast_begin)     to restart to apply a migration at all.
--   src/tools/scripts/              resolves the id from spell_name at run time
--     dev_grant_spell.ps1           ("SELECT id ... FROM spells WHERE spell_name = ?").
--   HARDCODED IDS IN C++            none. No literal 91, 1000 or any other spell id appears in src/.
--
--   THE ONE VISIBLE CONSEQUENCE, and it is why this migration preserves order rather than picking a
--   prettier one: `spells.id` is the client's WITHIN-CIRCLE SORT TIE-BREAK. The spell book sorts by
--   (circle, id) - client/in_game_screen.cpp:3082 - so renumbering rewrites the order rows appear in on a
--   book page. This file therefore ranks by the CURRENT id, which maps a dense sequence to itself and
--   leaves every row where it already sat. The renumber is invisible to a player. That the book's
--   secondary sort is an arbitrary primary key at all is a real design question, but it is a client
--   question and not one to settle inside a data migration.
--
-- ---------------------------------------------------------------------------------------------------
-- WHAT IT DOES: a pure ORDER-PRESERVING COMPACTION. Each row's new id is its rank among the current ids,
-- so relative order is exactly preserved and the block becomes dense from 1:
--
--   heal                      1 ->  1        great_stamina_recovery   28 ->  6
--   create_food               2 ->  2        blizzard                 91 ->  7
--   energy_bolt              10 ->  3        magic_missile          1000 ->  8
--   great_heal               21 ->  4
--   stamina_recovery         23 ->  5
--
-- The ranks are COMPUTED, not typed, so a spell hand-added to the live dev database during review is
-- carried along rather than left behind or collided with.
--
-- FROM HERE ON, A SEED MIGRATION OMITS THE id COLUMN and lets SQLite assign it. The upsert key for
-- `spells` becomes `spell_name`, which is UNIQUE, is already the cross-database key player.db stores, and
-- is the only name for a spell that was ever stable. Nothing in the schema can enforce "do not hand-assign
-- an id" - this comment is the enforcement.
--
-- `id INTEGER PRIMARY KEY` is SQLite's rowid alias and already auto-assigns; AUTOINCREMENT is deliberately
-- NOT added, for the reason 0012 already gives - it only adds a shadow sequence table to guarantee ids are
-- never REUSED. Reuse is harmless here and mild compaction is a small benefit: nothing persists a spell id
-- across a delete (character_spells holds names), and the client's cache is replaced whole on any change.
--
-- ---------------------------------------------------------------------------------------------------
-- HOW, and why it is three statements rather than one. The obvious one-liner
--
--   UPDATE spells SET id = (SELECT COUNT(*) FROM spells s2 WHERE s2.id <= spells.id);
--
-- IS WRONG, and quietly so. Its subquery reads the very table being updated, so each row's rank depends on
-- how many rows have already moved - and SQLite does not promise the order in which it visits rows. Walked
-- in ascending order it happens to give the right answer; walked in descending order it does not. That is
-- a migration that would corrupt the catalog on some future SQLite build and pass on this one.
--
-- So the mapping is computed ONCE, into a temp table, against the table as it stands. After that no
-- statement reads what it writes and the result cannot depend on visit order.
--
-- The +1000000 shift is what makes the rewrite collision-free: the parked range and the target range 1..N
-- are disjoint, so no row can ever land on an id another row still holds, whatever order they move in.
-- (Guarded on the current ceiling of 1000; no id in this table has ever been near a million.)
--
-- IDEMPOTENT, so it satisfies the re-runnable rule 0056-0059 follow: on an already-compacted table the
-- ranks are the ids, the shift moves them out and the rank brings them back to exactly where they were.
-- The DROP ... IF EXISTS is for the case where a failed earlier attempt rolled back the main schema but
-- left the temp database alone - temp tables live outside the migration's transaction.

DROP TABLE IF EXISTS temp.spell_id_reseed;

-- old id -> its rank among the current ids. Computed against the table BEFORE anything moves.
CREATE TEMP TABLE spell_id_reseed AS
	SELECT s.id AS old_id,
	       (SELECT COUNT(*) FROM spells s2 WHERE s2.id <= s.id) AS new_id
	FROM spells s;

-- Park every row far above both the old and the new range, so the rewrite below cannot collide.
UPDATE spells SET id = id + 1000000;

-- Bring each row down to its precomputed rank. Reads only the temp table.
UPDATE spells
SET id = (SELECT m.new_id FROM temp.spell_id_reseed m WHERE m.old_id = spells.id - 1000000);

DROP TABLE temp.spell_id_reseed;
