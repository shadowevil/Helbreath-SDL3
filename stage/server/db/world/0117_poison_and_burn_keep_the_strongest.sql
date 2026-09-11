-- release: 0.1.2-alpha
-- world.db schema v117: A RE-CAST OF POISON OR BURN KEEPS THE STRONGEST AND THE LONGEST.
-- Poison (6) and Burn (7) move from reapply_policy 2 (overwrite) to 4 (strongest), a policy the server's next
-- wave adds beside the four it has. For 4 to be a legal value the column's CHECK has to widen from BETWEEN 0
-- AND 3 to BETWEEN 0 AND 4 first, and section 1 says why that cannot be a plain UPDATE.
--
-- WHY. design/plans/spells.md 4.81. The user, 2026-09-10, asked what re-casting Poison or Burn on someone who
-- already carries it should do: "Keep the strongest and the longest." Under `overwrite` the arrival replaces
-- magnitude and expiry outright, so a weak or grazing re-cast could weaken a strong poison or cut a long burn
-- short - a pseudo-cure, cheaper than Cure itself. The ruling leaves the victim the HIGHER of the two
-- magnitudes and the LONGER of the two remaining times, so a re-cast can only ever make the status worse.
--
-- A POLICY OF ITS OWN, NOT A NEW MEANING FOR 2. The wards and holds that also overwrite are not part of the
-- ruling, and re-meaning an existing code would change them silently (4.81, "as data, not a special case").
-- The PM set the contract before either side was written, and the server agent restated it by mailbox:
--
--   status_effects.reapply_policy   4 = strongest     src/shared/game/spell.h `reapply_policy`, beside
--                                                     refuse 0, refresh 1, overwrite 2 and stack 3
--   seeded on                       6 poison, 7 burn
--
-- THE SERVER REQUIRES THIS FILE. The running server code requires world.db 0117 for Poison and Burn to use the
-- new policy. Before it they read 2 and go on overwriting. Whether the source and the tick interval follow
-- the stronger application or the newer one is the server's to state (4.81), not this table's.
--
-- WHAT MOVES, AND NOTHING ELSE DOES. One table, status_effects:
--
--   reapply_policy   CHECK BETWEEN 0 AND 3 -> BETWEEN 0 AND 4, and the column moves from fifth to last (section 3)
--   6 poison         reapply_policy 2 -> 4
--   7 burn           reapply_policy 2 -> 4
--
-- No row is inserted or deleted. No other status's policy moves, and no other cell of any status row. No other
-- table's rows or definition change, and no index is created or dropped.
--
-- Read from a checkpointed copy of the live database at schema 116 (branch dev-0.0.4-spells, HEAD 0e922e8).
--
-- DEPLOY WITH THE SERVER WAVE, NOT AHEAD OF IT. A binary built before that wave has no case for 4: HEAD's
-- world_runtime::apply_status switches on the policy with no default, so a 4 falls out of the switch without
-- touching the carried status. On such a binary a re-cast of Poison or Burn is therefore dropped as if the
-- policy were `refuse`. A first application still lands. That is a regression against today's overwrite for as
-- long as the mismatch lasts. The other direction is harmless: the new binary on a database before 0117 reads 2
-- and overwrites, which is what happens today.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE COLUMN IS BOUNDED, SO A PLAIN UPDATE IS NOT THE WHOLE MIGRATION.
--
-- 0055 declared `reapply_policy INTEGER NOT NULL DEFAULT 0 ... CHECK (reapply_policy BETWEEN 0 AND 3)`, and no
-- later file touched it: the live table's stored DDL still carries it. SQLite enforces a CHECK on UPDATE.
-- Measured on the live copy, setting poison and burn to 4 fails with "CHECK constraint failed: reapply_policy
-- BETWEEN 0 AND 3" and the file would roll back. The ceiling has to move first.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. NOT A TABLE REBUILD, BECAUSE status_effects IS A PARENT AND A MIGRATION CANNOT TURN FOREIGN KEYS OFF.
--
-- The only table rebuild in world.db's history is 0108's (create, copy, drop, rename), and `localization` had no
-- children. status_effects has two, measured on the live copy:
--
--   spell_outcomes.status_effect_id                   ON DELETE NO ACTION   52 rows name a status
--   status_effect_damage_modifiers.status_effect_id   ON DELETE CASCADE      4 rows (0078)
--
-- The runner opens every database with PRAGMA foreign_keys = ON and applies each file inside a transaction,
-- where that pragma is a documented no-op. The SQLite manual's rebuild procedure starts by turning foreign keys
-- off, so a migration cannot follow it. Both variants were run against the live copy under exactly the runner's
-- conditions:
--
--   0108's form as written       DROP TABLE status_effects fails, "FOREIGN KEY constraint failed": the 52 outcome
--                                rows are an immediate NO ACTION violation. The runner would refuse to boot.
--   the same, with               the DROP goes through, and its implicit DELETE FIRES THE CASCADE: inside the
--   defer_foreign_keys = ON      transaction status_effect_damage_modifiers held 0 of its 4 rows. The commit then
--                                failed on the 52 deferred outcome violations, but the cascade had already run.
--
-- stage/server/db/dev/player_force_combatant_engagement.sql records this same hazard for player.db's `characters`,
-- and here it is met on world.db. The way out that note names, rebuilding the children too, was not tried: it
-- would restate spell_outcomes' 120-line definition, which is the prose fork 0069 refused.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE CEILING MOVES BY 0069'S FORM: DROP THE COLUMN, ADD IT BACK.
--
-- 0069 replaced spell_outcomes.emits_beats' CHECK exactly this way. DROP COLUMN edits the one column's span out of
-- the stored CREATE TABLE text and rewrites each row in place. It runs no DELETE, so no foreign key action can
-- fire, and it touches no other table. Measured on the live copy: it commits, the 4 modifier rows and 52 outcome
-- references are intact, foreign_key_check is empty and integrity_check is ok. The measurements ran under SQLite
-- 3.50.4 while the server vendors 3.53.2 (external/sqlite); DROP COLUMN arrived in 3.35, as 0069 and 0108 state.
--
-- ITS PRICE, PAID EXPLICITLY:
--
--   THE VALUES. A dropped column's values are gone, and the re-added one reads its DEFAULT 0 on every row. So the
--   file first copies every status row aside, into a TEMP table inside the runner's transaction, and writes the
--   policies back from it after the ADD. Carrying them rather than restating 18 constants means a value tuned on
--   the live rows comes through as it is. The guard (section 5) compares against the same copy.
--
--   THE POSITION. The column comes back LAST, after persists_through_death, where it used to be fifth. No reader
--   can see that. Every read of status_effects goes through the access layer, whose row is a std::map keyed by
--   column NAME (src/shared/db/database.h), and all three reads take their cells by name: spell_service's status
--   load and cache_service's two status loads. A fresh replay puts the column in the same place, so a replayed
--   database and a migrated one still agree. For the next author of a status row: name the columns.
--
--   THE LEGEND. 0055 wrote what the codes mean as a comment inside the column's own definition, so the drop takes
--   the comment away with the span. The ADD writes it back with 4 added, in the same place in the definition, and
--   SQLite stores it, so the live schema text still says what each code means.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. A CEILING AT 4, NOT 0069'S FLOOR.
--
-- 0069 dropped emits_beats' ceiling for `>= 0` because that domain had proved open. This one keeps a ceiling,
-- because the contract says BETWEEN 0 AND 4 and because each code is a ruling on how a status behaves, not a
-- tuning knob: a code the server has no case for is exactly what the deploy note above describes going wrong.
-- The server's wave logs an unknown code by name at boot and disables that status rather than running it as
-- another policy. The next code, if one is ruled, costs another file of this shape.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. RE-RUNNABLE, ONE GUARD, AND NO INDEX.
--
-- The whole file is re-runnable, the two ALTERs included. On a database that already carries 0117, the DROP
-- finds the column (now last), the ADD puts it back, the copy holds the values the table held a moment before,
-- and the seed writes 4 over 4. Measured: a second application leaves every table, every cell and every stored
-- CREATE statement identical to the first. The runner applies the file once per database all the same, guarded
-- by schema_migrations and PRAGMA user_version, and a fresh 0001..0117 replay converges on the live-migrated copy.
--
-- THE GUARD is 0112's device, as 0114, 0115 and 0116 used it: a TEMP table whose CHECKs refuse a wrong outcome,
-- created and dropped inside the runner's transaction, so a wrong count rolls the whole file back and the runner
-- refuses to boot. Six counts, measured against the copy taken at the top of the file wherever a count needs a
-- "before":
--
--   the column is declared as the contract says, read back from the table's own entry in sqlite_master, and the
--   old ceiling appears nowhere in it;
--   status_effects still holds rows, so the comparisons below cannot pass on an empty table;
--   poison (6) and burn (7), matched on id AND name, both read 4;
--   no other status's policy differs from the value it held before the drop;
--   no other cell of any status row moved: every column but reapply_policy, compared in both directions;
--   and both children keep every row: the modifier count and the outcomes' status references are unchanged.
--
-- The guard does not ask what poison and burn held before. They held 2 on the live database, but requiring that
-- would make the file refuse its own second application, and the ruling sets 4 whatever they held.
--
-- No index: the server loads status_effects whole at boot.
--
-- ===================================================================================================

-- ---------------------------------------------------------------------------------------------------
-- 1. THE COPY. Header sections 3 and 5. Every status row as it stands, and the two children's counts, taken
-- before anything moves.

CREATE TEMP TABLE migration_0117_before AS SELECT * FROM status_effects;

CREATE TEMP TABLE migration_0117_children_before AS
SELECT
	(SELECT count(*) FROM status_effect_damage_modifiers) AS modifier_rows,
	(SELECT count(*) FROM spell_outcomes WHERE status_effect_id IS NOT NULL) AS outcome_status_refs;

-- ---------------------------------------------------------------------------------------------------
-- 2. THE CEILING. Header sections 1 to 4. The drop takes 0055's definition, legend and all; the add restores the
-- column with the legend extended and the ceiling at 4.

ALTER TABLE status_effects DROP COLUMN reapply_policy;

ALTER TABLE status_effects ADD COLUMN reapply_policy INTEGER NOT NULL DEFAULT 0
	-- 0 refuse (the 1999 default), 1 refresh, 2 overwrite, 3 stack, 4 strongest
	CHECK (reapply_policy BETWEEN 0 AND 4);

-- ---------------------------------------------------------------------------------------------------
-- 3. THE VALUES COME BACK. Header section 3. Every row takes its policy from the copy, by id. A row the copy
-- lacked would read NULL, and the NOT NULL would refuse the file.

UPDATE status_effects SET reapply_policy = (
	SELECT held.reapply_policy FROM temp.migration_0117_before AS held WHERE held.id = status_effects.id);

-- ---------------------------------------------------------------------------------------------------
-- 4. THE RULING. Header, WHY. Poison and burn keep the strongest and the longest.

UPDATE status_effects SET reapply_policy = 4 WHERE id IN (6, 7);

-- ---------------------------------------------------------------------------------------------------
-- 5. THE GUARD. Header section 5. Six counts, each refused by name if it is wrong.

CREATE TEMP TABLE migration_0117_guard (
	declared_as_contracted INTEGER NOT NULL
		CONSTRAINT reapply_policy_must_be_integer_not_null_default_0_between_0_and_4 CHECK (declared_as_contracted = 1),
	rows_present INTEGER NOT NULL
		CONSTRAINT status_effects_must_still_hold_its_rows CHECK (rows_present > 0),
	strongest_rows INTEGER NOT NULL
		CONSTRAINT poison_and_burn_must_keep_the_strongest CHECK (strongest_rows = 2),
	other_policies_moved INTEGER NOT NULL
		CONSTRAINT no_other_status_may_change_its_policy CHECK (other_policies_moved = 0),
	other_cells_moved INTEGER NOT NULL
		CONSTRAINT no_other_cell_may_move CHECK (other_cells_moved = 0),
	children_moved INTEGER NOT NULL
		CONSTRAINT the_children_must_keep_every_row CHECK (children_moved = 0)
);

-- `held_cells` and `live_cells` are every column but reapply_policy, before and after. Written once, read twice:
-- once in each direction of the EXCEPT.
WITH held_cells AS (
	SELECT id, internal_name, positive, exclusive_group, max_stacks, default_tick_ms, blocks_move, blocks_attack,
	       blocks_cast, blocks_pickup, speed_scale_pct, damage_floor_hp, defense_bonus, magic_damage_pct, display_id,
	       speed_modifier_factor, breaks_on_damage, cast_success_modifier_pct, jumbles_chat, hides_from_enemies,
	       inverts_movement, disguises_factions, breaks_on_cast, breaks_on_attack, masks_identity,
	       persists_through_death
	FROM temp.migration_0117_before
),
live_cells AS (
	SELECT id, internal_name, positive, exclusive_group, max_stacks, default_tick_ms, blocks_move, blocks_attack,
	       blocks_cast, blocks_pickup, speed_scale_pct, damage_floor_hp, defense_bonus, magic_damage_pct, display_id,
	       speed_modifier_factor, breaks_on_damage, cast_success_modifier_pct, jumbles_chat, hides_from_enemies,
	       inverts_movement, disguises_factions, breaks_on_cast, breaks_on_attack, masks_identity,
	       persists_through_death
	FROM status_effects
)
INSERT INTO migration_0117_guard (declared_as_contracted, rows_present, strongest_rows, other_policies_moved,
                                  other_cells_moved, children_moved)
SELECT
	(SELECT count(*) FROM sqlite_master
	 WHERE type = 'table'
	   AND name = 'status_effects'
	   AND instr(sql, 'reapply_policy INTEGER NOT NULL DEFAULT 0') > 0
	   AND instr(sql, 'CHECK (reapply_policy BETWEEN 0 AND 4)') > 0
	   AND instr(sql, 'BETWEEN 0 AND 3') = 0),
	(SELECT count(*) FROM status_effects),
	(SELECT count(*) FROM status_effects
	 WHERE reapply_policy = 4
	   AND ((id = 6 AND internal_name = 'poison') OR (id = 7 AND internal_name = 'burn'))),
	(SELECT count(*) FROM status_effects AS live
	 LEFT JOIN temp.migration_0117_before AS held ON held.id = live.id
	 WHERE live.id NOT IN (6, 7)
	   AND (held.id IS NULL OR live.reapply_policy IS NOT held.reapply_policy)),
	(SELECT count(*) FROM (SELECT * FROM held_cells EXCEPT SELECT * FROM live_cells))
		+ (SELECT count(*) FROM (SELECT * FROM live_cells EXCEPT SELECT * FROM held_cells)),
	(SELECT abs(modifier_rows - (SELECT count(*) FROM status_effect_damage_modifiers))
	        + abs(outcome_status_refs - (SELECT count(*) FROM spell_outcomes WHERE status_effect_id IS NOT NULL))
	 FROM temp.migration_0117_children_before);
DROP TABLE temp.migration_0117_guard;
DROP TABLE temp.migration_0117_children_before;
DROP TABLE temp.migration_0117_before;
