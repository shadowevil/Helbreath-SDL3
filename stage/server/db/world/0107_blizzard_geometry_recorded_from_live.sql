-- release: 0.1.1-alpha
-- world.db schema v107: BLIZZARD'S GEOMETRY WAS TUNED ON THE LIVE ROWS AND NEVER WRITTEN DOWN. Four
-- values existed only in bin/server/data/world.db and in no migration, so they would have vanished the
-- moment anyone rebuilt the database or cloned the repo fresh. This file records them.
--
-- THIS IS NOT A REVERT. The live values are the canonical ones and this migration makes the migration
-- history agree with them; it does not change how Blizzard plays. Nothing else in the file - four
-- UPDATEs against two tables, one spell, zero inserts, zero deletes, zero schema change. It is
-- deliberately alone in its own migration because it is the one correction in this cleanup wave that
-- can LOSE tuned work, so it must be reviewable and revertable without anything else riding along.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE FOUR VALUES, AND HOW THE DRIFT WAS FOUND.
--
-- Found by REPLAY, not by reading: all 106 migrations were applied into an empty database and every
-- table was diffed column-by-column against a checkpointed snapshot of the live world.db (taken through
-- its -wal sidecar - the main file alone is stale and would have shown nothing). world.db is never
-- written at runtime - there is no world.insert / world.update / world.remove anywhere in src/ - so the
-- replay MUST reproduce the live database exactly, and every difference is either drift or a bug in the
-- migrations. The replay converged on 50,794 gameobjects, 830 teleports, 101 creatures, 64 spells, 116
-- outcomes, 18 statuses, 448 localization rows and every other table byte-for-byte, with exactly two
-- rows differing:
--
--     table            row            column               live   migrations (from 0055)
--     -------------    -----------    ------------------    ----   ----------------------
--     spells           id 7 blizzard  area_x_tiles             1   3
--     spells           id 7 blizzard  area_y_tiles             1   3
--     spells           id 7 blizzard  line_length_tiles       13   9
--     spell_outcomes   id 3 (o3)      radius                   1   3
--
-- (A third difference, all 448 localization.date_updated values, is not drift: that column is seeded
-- with strftime('%s','now') and so cannot replay identically by construction. It is retired in 0108,
-- and one reason given there is that it is the only thing standing between this verification method and
-- a clean bit-for-bit result.)
--
-- IN PLAIN TERMS: someone narrowed the splash box from 7x7 to 3x3 and lengthened the corridor from eight
-- steps to twelve, on the live rows, and never wrote the migration. `area_x_tiles` / `area_y_tiles` are
-- HALF-EXTENTS (0055's own note: "the 3/3 in Magic.cfg is a 7x7 box, not a 3x3 one"), so 3 -> 1 is
-- 7x7 -> 3x3. `line_length_tiles` is the exclusive end of the corridor walk i = line_start..length, so
-- 9 -> 13 turns eight steps into twelve. `spell_outcomes` id 3 is Blizzard's ordinal 3 - the damage
-- burst on the aim tile - and its `radius` is the same half-extent measure: 3 -> 1 is 7x7 -> 3x3.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. WHY THE LIVE VALUES ARE THE CANONICAL ONES AND THE MIGRATIONS ARE THE STALE COPY. Four independent
-- records, none of which is the database itself:
--
--   THE DESIGN LEDGER. design/plans/spells.md decision 4.64, dated 2026-09-08, is written against the
--   live numbers and quotes them directly while ruling on a rider footprint:
--
--       ord 1  damage       target 5 (corridor)  radius 1     37-59
--       ord 2  apply chill  target 5 (corridor)  radius 0     2000 ms
--       ord 3  damage       target 3 (aim)       radius 1     37-59
--       ord 4  damage       target 2 (self)      radius 0     37-59
--
--   That is `radius 1` on ordinal 3, in a decision the user made the day before this file was written.
--   The migrations say 3. The ledger is the record; the migration is the omission.
--
--   THE USER-FACING CHANGELOG for the release that shipped Blizzard says "Blizzard's ice reaches as far
--   as you are allowed to aim it" (commit dafdff1). A twelve-step corridor is what that sentence
--   describes; an eight-step one is shorter than the nine-tile cast range it is aimed with.
--
--   THE WHOLE BRANCH HAS BEEN PLAYED AND TUNED AT THESE VALUES. Every Blizzard cast anyone has seen,
--   every spell-effect verification pass, and every judgement recorded about how it feels, was made
--   against 3x3 and twelve steps.
--
--   A BACKUP SET FROM 2026-09-06 WAS LABELLED `blizzard-line-length-13`, recorded by the review pass
--   that found this. Stated as second-hand: .backups/ holds 25 sets today and that one has since been
--   purged, so this file cites it as evidence the review saw, not evidence it re-measured.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. WHY NOTHING DETECTED IT, AND WHY THAT IS NOT AN APPEND-ONLY FAILURE.
--
-- APPEND-ONLY INTEGRITY WAS NEVER VIOLATED. All 125 migrations across the three databases still
-- checksum-match what `schema_migrations` recorded for them - zero edited files, zero renumbering, zero
-- deletions. Every migration naming Blizzard was traced (0076, 0084, 0086, 0087, 0090, 0092) and none
-- touches geometry; 0101 even records having verified that it had NOT changed Blizzard's geometry
-- columns. Nothing in the history is wrong.
--
-- THE CHANGE WAS MADE OUTSIDE THE MIGRATION SYSTEM ENTIRELY - an UPDATE typed straight at the live
-- database - and that is the one thing a checksum over migration files cannot see. A checksum answers
-- "did a migration change after it ran"; it cannot answer "did the data change without a migration".
-- The only detector for the second question is the replay diff in section 1, which is why the method is
-- written down here rather than just its result.
--
-- THAT IS ALSO NOT A REASON TO STOP TUNING ON LIVE ROWS. claude_docs/team_workflow.md asks for exactly
-- that - iterate on the live value, write ONE migration when the number settles - because the
-- alternative is thirty permanent migrations to reach the thirty-first. What went wrong here is only the
-- second half: the migration was never written. The habit that costs nothing and would have caught it is
-- the one the same doc already asks for - say which values are LIVE-ONLY whenever they are reported, so a
-- number that exists as a live row and not in a migration is never mistaken for a recorded one.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. WHAT A READER SHOULD SEE AFTER THIS FILE. Replaying 0001..0107 into an empty database now
-- reproduces the live spells and spell_outcomes tables exactly, and `spells` id 7 reads:
--
--     area_x_tiles 1   area_y_tiles 1   line_start_tiles 2   line_length_tiles 13   line_width_tiles 1
--
-- Both statements are guarded by the value they are correcting, so re-running this file against a
-- database that is already correct is a no-op rather than a silent second change, and applying it to a
-- database somebody has tuned FURTHER cannot quietly stamp on that work.

UPDATE spells
SET area_x_tiles = 1,
    area_y_tiles = 1,
    line_length_tiles = 13
WHERE spell_name = 'blizzard'
  AND area_x_tiles = 3
  AND area_y_tiles = 3
  AND line_length_tiles = 9;

UPDATE spell_outcomes
SET radius = 1
WHERE id = 3
  AND radius = 3
  AND set_id = (SELECT id FROM spell_outcome_sets WHERE internal_name = 'blizzard')
  AND ordinal = 3;
