-- release: 0.1.2-alpha
-- world.db schema v116: A STATUS MAY PERSIST THROUGH DEATH, AND TODAY NONE DOES.
-- One column on status_effects, 0 on every row. It lands the vocabulary of design/plans/spells.md 4.79 ahead of
-- its first use, exactly as 0096 landed breaks_on_damage.
--
-- WHY. The user, 2026-09-10, ruling on the client agent's finding that a status's body light outlived its
-- corpse: "Yes statuses should all clear on death" - and, the same day, "Except for statuses that may, in the
-- future, persist through death." Whether a status persists is a property of the STATUS, so it is a column and
-- not a list in the death path; the user does not want hard-coded data where it might be modified (relayed by
-- the PM with the contract). 4.79 records the ruling, and the PM set the contract before either side was
-- written:
--
--   status_effects.persists_through_death   INTEGER NOT NULL DEFAULT 0, CHECK IN (0, 1)
--                                           1 = the status survives its carrier's death
--
-- The server's next wave reads it: every death path - melee, spell, field, status tick and debug kills, on
-- players and creatures alike - clears the victim's statuses EXCEPT those whose row says 1, and announces the
-- set that remains. That wave requires world.db 0116. The client needs nothing: it replaces its view with the
-- post-death set it is sent.
--
-- WHAT MOVES, AND NOTHING ELSE DOES. One table gains one column, and each of its 18 rows reads 0. No row is
-- inserted or deleted, no other column changes type, default, constraint or meaning, and no table or index is
-- created or dropped.
--
--   status_effects   + persists_through_death                                          (sections 1, 2)
--
-- Read from a checkpointed copy of the live database at schema 114, migrated through 0115.
--
-- NO DEPLOY HAZARD. Nothing reads the column before the server wave that requires it, and every reader of
-- status_effects takes its cells by column name, so one more column changes nothing under the binaries before
-- it: their death paths keep clearing every status, which is exactly what 0 says.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE COLUMN, IN THE TABLE'S OWN BOOLEAN FORM.
--
-- Declared exactly as 0096 declared breaks_on_damage and 0104 breaks_on_cast and breaks_on_attack - INTEGER NOT
-- NULL DEFAULT 0 with CHECK (<column> IN (0, 1)) - and legal under SQLite's ADD COLUMN rules: a non-null literal
-- default, no PRIMARY KEY or UNIQUE, no foreign key, and a CHECK the default satisfies.
--
-- 0 IS THE RULING, NOT A PLACEHOLDER. It means the status clears on death, which is what every status does
-- today and what the user ruled every status does unless its own row says otherwise.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE SEED: 0 ON EVERY ROW.
--
-- The ADD already fills every existing row with its default. The seed is written out anyway, as one UPDATE to a
-- constant, so "no status persists through death today" is a statement in this file rather than an inference
-- from a DEFAULT, and so the file has a re-runnable body below its ALTER.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. RE-RUNNABLE FROM THE SEED DOWN, ONE GUARD, AND NO INDEX.
--
-- The UPDATE writes a constant to every row, so a second application of it writes the same bytes, and a fresh
-- 0001..0116 replay converges on the live-migrated database. The ALTER is not idempotent - a re-run raises
-- "duplicate column name" and the runner rolls the whole file back - and it does not need to be: the runner
-- applies a file exactly once per database, guarded by schema_migrations and PRAGMA user_version, which is the
-- form 0081 section 7, 0096 and 0104 state for their own columns.
--
-- THE GUARD is 0112's device, as 0114 and 0115 used it: a TEMP table whose CHECKs refuse a wrong outcome,
-- created and dropped inside the runner's transaction, so a wrong count rolls the whole file back and the
-- runner refuses to boot. Three counts:
--
--   the column is declared as the contract says, read back from the table's own entry in sqlite_master;
--   status_effects still holds its rows, so the next count cannot pass on an empty table;
--   and no status row reads anything but 0.
--
-- No index: the server loads `status_effects` whole at boot.
--
-- ===================================================================================================

-- ---------------------------------------------------------------------------------------------------
-- 1. THE COLUMN. Header section 1.

ALTER TABLE status_effects ADD COLUMN persists_through_death INTEGER NOT NULL DEFAULT 0
	CHECK (persists_through_death IN (0, 1));

-- ---------------------------------------------------------------------------------------------------
-- 2. THE SEED. Header section 2. Every row, no WHERE.

UPDATE status_effects SET persists_through_death = 0;

-- ---------------------------------------------------------------------------------------------------
-- 3. THE GUARD. Header section 3. Three counts, each refused by name if it is wrong.

CREATE TEMP TABLE migration_0116_guard (
	declared_as_contracted INTEGER NOT NULL
		CONSTRAINT persists_through_death_must_be_integer_not_null_default_0_in_0_or_1 CHECK (declared_as_contracted = 1),
	rows_present INTEGER NOT NULL
		CONSTRAINT status_effects_must_still_hold_its_rows CHECK (rows_present > 0),
	rows_persisting INTEGER NOT NULL
		CONSTRAINT no_status_may_persist_through_death_today CHECK (rows_persisting = 0)
);
INSERT INTO migration_0116_guard (declared_as_contracted, rows_present, rows_persisting)
SELECT
	(SELECT count(*) FROM sqlite_master
	 WHERE type = 'table'
	   AND name = 'status_effects'
	   AND instr(sql, 'persists_through_death INTEGER NOT NULL DEFAULT 0') > 0
	   AND instr(sql, 'CHECK (persists_through_death IN (0, 1))') > 0),
	(SELECT count(*) FROM status_effects),
	(SELECT count(*) FROM status_effects WHERE persists_through_death <> 0);
DROP TABLE temp.migration_0116_guard;
