-- release: 0.1.2-alpha
-- world.db schema v112: THE DAMAGE-TYPE MODEL (design/plans/spells.md 4.73b) - THE ASPECT DATA REBUILT.
-- SUPERSEDES THE STRUCTURE 0111 SEEDED, AND CLOSES spells.md 4.70.
--
-- 0111 was correct for the design it was written against - 4.63's forest of elements and sub-elements -
-- and is not edited. The design changed the day after it shipped; append-only means the correction is
-- this file.
--
-- THREE TABLES MOVE AND NOTHING ELSE. `aspects` keeps seven rows, gains two and loses eight;
-- `spell_aspects` re-seeds all sixty-four spells to exactly one base type; `status_effect_damage_modifiers`
-- re-keys the two magic wards. No table is created or dropped, no column is added, dropped or retyped,
-- and `spells.element` is NOT touched (section 6).
--
-- The user's design, 2026-09-10 - 4.73, refined through 4.73a to 4.73b within the day:
--
--   "Magic, Fire, Ice, Earth, Lightning - these are technically the only classifications we really need.
--    Magic being the default for utility spells"
--   "But elements can be their own base type as well"
--   "Magic Protection blocks spells and elemental damage. But not physical damage."
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE MODEL, AND THE ONE NODE NOBODY SEES.
--
--     physical   5   -> melee 18, arrow 12
--     magic      6   \
--     earth      1    |
--     fire       3    +-> five base types with no sub-types, all five under elemental 19
--     ice        4    |
--     lightning  2   /
--     elemental 19       HIDDEN: a root nothing declares and nothing displays
--
-- "SPELL" IS NOT A NODE. A spell is what a hit IS when it carries an element and no physical: Fireball is
-- fire, Heal is magic, and a fire sword's second pass is fire too. One direction only - a physical hit may
-- carry an element as a SECOND pass; a spell never carries physical.
--
-- `elemental` EXISTS FOR ONE REASON, AND IT IS ARITHMETIC. A modifier row keys on ONE aspect, and the rows a
-- pass matches MULTIPLY. Seeding Magic Protection as five 50% rows, one per element, would leave a pass
-- carrying two elements at 25% - the double-dip 4.73 found. One row on a common parent matches once however
-- many elements the pass carries, because the closure puts `elemental` into the set exactly once. That is
-- the whole of its job: it is never displayed, never a tooltip word, never a type a player or designer
-- reasons about, and never DECLARED by a spell - it is reached only through `parent_id`. Documented here
-- rather than CHECKed, for 0111's reason: a CHECK naming one row's id is a table rebuild to relax (0055).
--
-- `magic` IS NOW ONE OF THE FIVE, not the root it was in 0111. 4.73b lists it among the base types that
-- share the group, and it is "the default for utility spells". Its place under `elemental` is what lets one
-- ward row catch Heal and Fireball alike.
--
-- `melee` IS NEW BECAUSE `physical` NOW HAS TWO SUB-TYPES rather than one. Berserk stays keyed on `physical`
-- and reaches both through the parent link. Nothing in this file declares `melee`: it is a swing's to
-- carry, not a spell's.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE CODES. SEVEN KEEP THEIR NUMBERS, TWO ARE APPENDED, AND ONLY NAMES AND PARENTS CHANGE.
--
--     code   0111                          0112
--       1    earth      root               earth      under elemental
--       2    air        root               lightning  under elemental    RENAMED
--       3    fire       root               fire       under elemental
--       4    water      root               ice        under elemental    RENAMED
--       5    physical   root               physical   root               unchanged
--       6    magic      root               magic      under elemental
--      12    arrow      under physical     arrow      under physical     unchanged
--      18    -                             melee      under physical     NEW
--      19    -                             elemental  root               NEW, HIDDEN
--
-- 1 TO 4 CANNOT MOVE: `spells.element` has stored them since 0059, and the first five `damage_type` values
-- ARE `damage_element` on the wire. 4.73 found the codes already had the right shape - "Every spell
-- genuinely filed under `air` is lightning, every one genuinely under `water` is ice" - so the rename is the
-- whole correction for every spell that was filed honestly, and not one stored code changes.
--
-- 18 AND 19, NOT 16 AND 17. 0111 reserved 16 for `stone` and 17 for `force`, sub-elements this model
-- retires. Neither was ever seeded, and both stay UNUSED rather than being handed to `melee` and
-- `elemental`, so that no code in this schema has ever been promised to two names. The next free code is 20.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. EIGHT CODES RETIRE, AND THEIR ROWS ARE DELETED RATHER THAN KEPT.
--
--      7 poison    8 electric    9 blood    10 shadow    11 light    13 energy    14 burn    15 ice
--
-- DELETED, NOT TOMBSTONED, for three reasons:
--
--   A KEPT ROW KEEPS ITS PARENT. `poison` would still sit under `earth` and `burn` under `fire`, so the
--   table would go on describing the forest 4.73b retires - and the server's loader reads every row into
--   the forest it walks. A row a reader loads and nothing may carry is the unread data 0108 retired, and
--   the kind of row 0111 refused to seed for `stone` and `force`.
--   A TOMBSTONE CANNOT KEEP ITS NAME. 15 holds `ice`, which code 4 takes below, so a kept 15 would need an
--   invented name and every reader a rule to skip it - a second kind of row, made up for rows nothing reads.
--   NOTHING CAN STILL REFERENCE THEM, AND THAT IS ENFORCED RATHER THAN HOPED. `spell_aspects.aspect_id` is a
--   foreign key the runner enforces (`PRAGMA foreign_keys = ON` at open), so the DELETE fails this
--   migration if any declaration survived section 2. `status_effect_damage_modifiers.damage_type` has NO
--   foreign key - it predates `aspects` by thirty-three migrations - so section 4 guards it with a count
--   before deleting. Measured first: no modifier row keys any of the eight (the live table holds four rows,
--   on 6, 12, 6 and 5), and 4.73 had already found that no modifier row ever keyed a sub-element.
--
-- DELETING A ROW DOES NOT FREE ITS NUMBER. damage.h's rule - "CODES ARE STABLE AND ARE NEVER RENUMBERED",
-- and a new aspect "is APPENDED, never inserted" - is about MEANING: a content cache, a log line or an old
-- branch's database that says 7 must never read as something new. Codes 7 to 17 are burned. The gaps in
-- `aspects.id` are the visible half of that rule and this paragraph is the other.
--
-- THE NAMING TRAP DECIDES THE STATEMENT ORDER. `aspects.internal_name` is UNIQUE, and 15 is `ice` until this
-- file retires it. Both constraints were measured on a copy of the live database: renaming 4 to `ice` first
-- is refused ("UNIQUE constraint failed: aspects.internal_name"), and deleting 15 first is refused ("FOREIGN
-- KEY constraint failed") because `spell_aspects` still declares it. So: re-seed the declarations, re-key
-- the wards, guard, delete, and only then rename.
--
-- AND IT IS WHY EVERY ASPECT IN THIS FILE IS A LITERAL CODE, where 0111 joined on `internal_name`. Inside
-- this file the name `ice` means 15 until section 5 and 4 after it, so a seed joining `aspects` on the name
-- would declare the retiring code on a first application and the surviving one on a second - wrong once, and
-- not re-runnable. The codes are the contract; the names are what this file changes.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE SIXTY-FOUR: ONE DECLARED BASE TYPE EACH, AS THE USER APPROVED THEM (spells.md 4.73b).
--
--     magic      38    the 25 that carried element 0, and the 13 below
--     earth       9    poison, mass_poison, poison_cloud, cloud_kill, tremor, spike_field, earth_shock_wave,
--                      earthworm_strike, armor_break
--     fire        6    fire_ball, fire_strike, fire_wall, fire_field, mass_fire_strike, meteor_strike
--     ice         6    chill_wind, ice_strike, mass_chill_wind, mass_ice_strike, ice_storm, blizzard
--     lightning   5    lightning_arrow, lightning, mass_lightning_arrow, lightning_bolt, lightning_strike
--
-- THIS CLOSES 4.70. Thirteen spells were filed under a 1999 element by accident, and all thirteen become
-- magic - the seven 4.70 asked about, and the six 0111's Rule A had already moved out of `air`:
--
--     from air (2)     energy_bolt, magic_missile, triple_energy_bolt, energy_strike, mass_magic_missile,
--                      bloody_shock_wave, resurrection, illusion_movement, mass_illusion_movement
--     from earth (1)   cure, summon_creature, scan
--     from water (4)   heal
--
-- WHAT IS REPLACED, EXACTLY. Nine of 0111's rows already say what 4.73b says - the five earth impact spells
-- and the four fire spells 0111 left bare - and are not deleted. Fifty-five are: the 48 that declare a
-- retiring code, and the seven that declare a root this table moves to magic. The seven are deleted BY
-- (spell, aspect) PAIR rather than by spell, so a second aspect a later migration gives one of those spells
-- survives a replay of this file. The sixty-four are then inserted whole, one list per base type, with
-- ON CONFLICT DO NOTHING: the nine kept rows are restated, and the file reads as the complete assignment.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. THE PROTECTIONS, AND WHAT EACH ONE NOW REACHES.
--
--     magic_protection            6 -> 19    re-keyed
--     absolute_magic_protection   6 -> 19    re-keyed
--     berserk                     5          unchanged
--     arrow_protection           12          unchanged
--
-- RE-KEYED BY UPDATE, so `protection_pct` and `damage_modifier_factor` ride along untouched. This file
-- restates no balance number; whatever the database being migrated holds is what it keeps.
--
-- THE CLOSURE IS NOW   aspects_of(pass) = { declared } U { every ancestor through parent_id }   and nothing
-- else - 4.73b retires 0111 section 5's unconditional `magic` term. Under it, and PROVED BY QUERY on the
-- migrated database rather than inferred: every one of the sixty-four spells closes over 19, so both wards
-- reach every spell; and no spell closes over 5, 12 or 18, so Berserk and Arrow Protection reach none. A
-- fire sword's two passes give 4.73b's table exactly: {melee} closes to {melee, physical} - doubled by
-- Berserk, not warded - and {fire} closes to {fire, elemental} - warded, not doubled.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. `spells.element` IS NOT TOUCHED.
--
-- After this file, 38 rows' `element` does not name their declared aspect. Twenty-five read 0 because the
-- five-code `damage_element` set has no code for magic at all. Thirteen read the accident section 4
-- corrects - Heal still reads 4, which is now NAMED `ice`: a transcription of Magic.cfg, not a claim.
--
-- Zeroing the thirteen was checked and rejected for the reason 0111 section 6 measured: the client gates its
-- spell damage number on `element != none` and falls through to the melee readout otherwise, so the change
-- would ship a client regression from a data migration. `spell_aspects` is authoritative wherever the two
-- disagree - 0111's convention, unchanged - and the server derives the displayed element from it. The
-- column's own comment in 0055 still reads "1 earth, 2 air, 3 fire, 4 water": its CODES are right, and its
-- NAMES are superseded here.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. TEXT THIS FILE LEAVES STALE, SAID SO RATHER THAN FIXED.
--
-- The comments 0111 stored inside the CREATE TABLE text of `aspects` and `spell_aspects` describe the forest
-- ("NULL is a ROOT - something that exists in the world without a caster", "plus `magic` because the pass
-- was cast at all"). This header supersedes both. Refreshing embedded comments costs a table rebuild, and
-- `aspects` is the target of two foreign keys that cannot be suspended inside the runner's transaction
-- (`PRAGMA foreign_keys` is a no-op there), so prose does not earn one.
--
-- `localization` needs nothing: no row names an aspect code, and the element words its text does contain
-- are prose (the "air" that Create Food draws food out of and both Defense Shields harden) or a spell's own
-- name ("Lightning Bolt", "Ice Storm").
--
-- ---------------------------------------------------------------------------------------------------
-- 8. WHAT THE SERVER OWES FOR ANY OF THIS TO REACH GAMEPLAY.
--
--   1. The closure of section 5 with NO `magic` floor. Left in, it would not double-dip - `magic` and `fire`
--      share one group - but every spell would match any future rule keyed on `magic` itself, which is the
--      targeting precision 4.73b exists to give.
--   2. `shared/game/damage.h` at these codes: earth 1, lightning 2, fire 3, ice 4, physical 5, magic 6,
--      arrow 12, melee 18, elemental 19 - with 7 to 17 recorded as never reused.
--   3. The displayed type of a hit is its DECLARED aspect, never an ancestor; `elemental` is never shown.
--   4. Nothing new in the loader: no retired code survives in any table, so neither its dropped-aspect nor
--      its dropped-declaration warning has anything to fire on.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. RE-RUNNABLE, ONE GUARD, AND NO INDEX.
--
-- Every statement is keyed: upserts on the primary key, deletes by literal code or (spell, aspect) pair, and
-- the re-key on (status, damage_type = 6), which matches nothing the second time. A second application
-- writes identical rows, and a fresh 0001..0112 replay converges on the live-migrated database.
--
-- THE GUARD in section 4 is a TEMP table whose CHECK refuses a non-zero count - the only way a plain SQL
-- script can fail itself on a query result. It is created and dropped inside this migration's transaction
-- and leaves nothing behind. If it ever fires, the runner rolls the whole file back and refuses to boot,
-- which beats a ward row silently keyed on a code that no longer exists.
--
-- No index, for 0111's reason: the server loads all three tables whole at boot.
--
-- ===================================================================================================

-- ---------------------------------------------------------------------------------------------------
-- 1. THE TWO APPENDED CODES. Header sections 1 and 2. Created first, so nothing below keys on a code the
-- table does not yet hold.

INSERT INTO aspects (id, internal_name, parent_id) VALUES
	(18, 'melee',     5),       -- a swing; Berserk reaches it through `physical`
	(19, 'elemental', NULL)     -- THE HIDDEN GROUP: never declared, never displayed. The wards' key.
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name, parent_id = excluded.parent_id;

-- ---------------------------------------------------------------------------------------------------
-- 2. THE DECLARATIONS. Header section 4. Every aspect is a literal code - header section 3 says why.

-- 2a. The 48 rows that declare a retiring code.
DELETE FROM spell_aspects WHERE aspect_id IN (7, 8, 9, 10, 11, 13, 14, 15);

-- 2b. The seven that declare a 1999 root the approved table moves to magic - by (spell, aspect) pair.
DELETE FROM spell_aspects
	WHERE (aspect_id = 2 AND spell_id IN (SELECT id FROM spells
	                                      WHERE spell_name IN ('resurrection', 'illusion_movement',
	                                                           'mass_illusion_movement')))
	   OR (aspect_id = 1 AND spell_id IN (SELECT id FROM spells
	                                      WHERE spell_name IN ('cure', 'summon_creature', 'scan')))
	   OR (aspect_id = 4 AND spell_id IN (SELECT id FROM spells WHERE spell_name = 'heal'));

-- 2c. magic (6): the twenty-five that carried element 0 and read as blank.
INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT id, 6 FROM spells
	WHERE spell_name IN ('create_food', 'great_heal', 'stamina_recovery', 'great_stamina_recovery',
	                     'defense_shield', 'greater_defense_shield', 'magic_protection', 'arrow_protection',
	                     'cancellation', 'absolute_magic_protection', 'hold_person', 'paralyze', 'berserk',
	                     'inhibition_casting', 'celebrating_light', 'possession', 'invisibility',
	                     'detect_invisibility', 'confuse_language', 'confusion', 'mass_confusion', 'recall',
	                     'stamina_drain', 'illusion', 'mass_illusion')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- 2d. magic (6): the thirteen 1999 accidents. THIS CLOSES spells.md 4.70.
INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT id, 6 FROM spells
	WHERE spell_name IN ('energy_bolt', 'magic_missile', 'triple_energy_bolt', 'energy_strike',
	                     'mass_magic_missile', 'bloody_shock_wave', 'resurrection', 'illusion_movement',
	                     'mass_illusion_movement',                    -- these nine were air (2)
	                     'cure', 'summon_creature', 'scan',           -- these three were earth (1)
	                     'heal')                                      -- and this one was water (4)
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- 2e. earth (1): the poison spells and the impact spells, one base type. 4.73: "Earth now holds both".
INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT id, 1 FROM spells
	WHERE spell_name IN ('poison', 'mass_poison', 'poison_cloud', 'cloud_kill', 'tremor', 'spike_field',
	                     'earth_shock_wave', 'earthworm_strike', 'armor_break')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- 2f. fire (3).
INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT id, 3 FROM spells
	WHERE spell_name IN ('fire_ball', 'fire_strike', 'fire_wall', 'fire_field', 'mass_fire_strike',
	                     'meteor_strike')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- 2g. ice (4). Still named `water` until section 5; the code is what is stored.
INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT id, 4 FROM spells
	WHERE spell_name IN ('chill_wind', 'ice_strike', 'mass_chill_wind', 'mass_ice_strike', 'ice_storm',
	                     'blizzard')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- 2h. lightning (2). Still named `air` until section 5. Exactly the five spells 0105 gave electrocuted riders.
INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT id, 2 FROM spells
	WHERE spell_name IN ('lightning_arrow', 'lightning', 'mass_lightning_arrow', 'lightning_bolt',
	                     'lightning_strike')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- ---------------------------------------------------------------------------------------------------
-- 3. THE WARDS. Header section 5. Re-keyed, not restated: the percentages ride along.

UPDATE status_effect_damage_modifiers
	SET damage_type = 19
	WHERE damage_type = 6
	  AND status_effect_id IN (SELECT id FROM status_effects
	                           WHERE internal_name IN ('magic_protection', 'absolute_magic_protection'));

-- ---------------------------------------------------------------------------------------------------
-- 4. THE EIGHT RETIRING CODES. Header section 3.
--
-- 4a. THE GUARD. `status_effect_damage_modifiers.damage_type` has no foreign key, so nothing else would stop
-- a modifier row outliving its aspect. `spell_aspects` needs no guard: its foreign key refuses 4b outright.

CREATE TEMP TABLE migration_0112_guard (
	modifier_rows_on_retired_aspects INTEGER NOT NULL
		CONSTRAINT no_modifier_row_may_key_a_retired_aspect CHECK (modifier_rows_on_retired_aspects = 0)
);
INSERT INTO migration_0112_guard (modifier_rows_on_retired_aspects)
SELECT count(*) FROM status_effect_damage_modifiers WHERE damage_type IN (7, 8, 9, 10, 11, 13, 14, 15);
DROP TABLE temp.migration_0112_guard;

-- 4b. Nothing declares them and nothing is keyed on them. All eight are leaves, so no parent_id points here.
DELETE FROM aspects WHERE id IN (7, 8, 9, 10, 11, 13, 14, 15);

-- ---------------------------------------------------------------------------------------------------
-- 5. THE SURVIVORS, RENAMED AND RE-PARENTED. After 4b, so `ice` is free for code 4. This statement and
-- section 1 together are the whole table.

INSERT INTO aspects (id, internal_name, parent_id) VALUES
	(1,  'earth',     19),
	(2,  'lightning', 19),      -- was `air`
	(3,  'fire',      19),
	(4,  'ice',       19),      -- was `water`
	(5,  'physical',  NULL),    -- unchanged: the other root
	(6,  'magic',     19),      -- was a root; now one of the five, and the default for utility spells
	(12, 'arrow',     5)        -- unchanged
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name, parent_id = excluded.parent_id;
