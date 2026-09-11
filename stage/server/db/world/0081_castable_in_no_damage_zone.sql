-- release: 0.1.1-alpha
-- world.db schema v81: A SPELL NOW SAYS FOR ITSELF WHETHER A NO-DAMAGE ZONE MAY REFUSE IT. One column is
-- added to `spells`, defaulting to REFUSED, and eleven of the thirty-four rows opt out of the gate. No
-- existing column changes meaning and no other table is touched.
--
-- WHY. 0079 section 5 reported a latent collision rather than fixing it: Cancellation is `category 1`
-- (offensive), the zone gate at world_runtime.cpp:4900 refuses any offensive spell where the map forbids
-- damage, and so the moment a town is flagged a player would be unable to strip their own wards in town -
-- a cleanse refused as though it were an attack. The user ruled on it:
--
--     "This should be an exception. The damage gate should mitigate damage and damaging spells such as
--      poisons. But spells that are offensive but cause no damage are valid."
--
-- and then chose the mechanism, which is the more important half of the ruling:
--
--     "We could mitigate all of this with a column flag, 'Castable in no damage zone' but that makes it
--      explicit instead of implicit."
--
-- ---------------------------------------------------------------------------------------------------
-- 1. WHY A COLUMN AND NOT A DERIVED RULE. THE PM PROPOSED DERIVING THIS FROM THE OUTCOME SET AND THE
-- USER'S EXPLICIT COLUMN IS BETTER, FOR A REASON THAT IS WORTH STATING RATHER THAN ASSUMED.
--
-- A derived rule answers "DOES THIS SPELL DEAL DAMAGE". The gate's real question is "IS THIS SPELL
-- ALLOWED HERE". Those two are the same today and they come apart the moment a design wants a damaging
-- spell permitted somewhere or a harmless one refused - an arena that allows fire and forbids nothing
-- else, a shrine that refuses every cast including a heal. Under derivation that intent has no home: the
-- only way to express "allowed here" would be to add or remove a damage OUTCOME, which changes what the
-- spell DOES in order to change where it may be cast. The column separates permission from mechanics and
-- keeps each one editable without lying about the other.
--
-- AND THE DERIVATION IS ALSO HARDER THAN IT LOOKS, WHICH WAS MEASURED HERE RATHER THAN ARGUED. The
-- obvious predicate - "the outcome set contains a `damage` row (kind 1)" - gets TWO of the thirty-four
-- spells WRONG, and they are exactly the two the user named as the boundary case. Live rows:
--
--     poison       (id 31, circle 2)   outcomes: apply_status(poison)     <-- NO damage row
--     mass_poison  (id 32, circle 5)   outcomes: apply_status(poison)     <-- NO damage row
--
-- Both deal all of their harm through the status, so the naive predicate would have declared both
-- harmless and let a player poison a town square. Getting them right by derivation means chasing the
-- status id into `status_effects` and noticing that poison (id 6) is the one row carrying
-- `default_tick_ms 12000` and `damage_floor_hp 1` - a damage-over-time rider expressed in a different
-- table. A rule that has to join two tables and interpret a tick interval to answer a yes/no question is
-- a rule that will be got wrong by the next person who adds a status.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE DEFAULT IS 0 AND THAT IS THE WHOLE SAFETY ARGUMENT OF THIS FILE.
--
-- `DEFAULT 0` means NOT CASTABLE: a spell added after today is refused in a safe zone until someone
-- deliberately says otherwise. The two failure modes are not symmetric and the default is chosen against
-- the worse one:
--
--   FORGOTTEN ON A HARMLESS SPELL   a missing convenience. A player cannot heal in town, notices
--                                   immediately, and the fix is one UPDATE.
--   FORGOTTEN ON A DAMAGING SPELL   a damaging spell castable in town. Nobody notices until it is used
--                                   on somebody, and the safe zone was the feature.
--
-- So the safe direction is the one that REFUSES, and the default is the direction a forgotten column
-- falls in. This is the same reasoning 0077 used when the protection columns were inverted to reduction
-- with a default of 0: the value a row gets by nobody thinking about it must be the inert one.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE SEED: ALL THIRTY-FOUR SPELLS WERE WALKED AGAINST THE LIVE ROWS, not against a list. The verdict
-- was produced by joining `spells` to `spell_outcomes` on the live world.db (user_version 80, read with
-- its -wal present) and reading every outcome kind of every spell. ELEVEN ARE FLAGGED 1:
--
--   heal                    (c0, id  1, cat 0)   heal
--   create_food             (c0, id  2, cat 0)   create_item, create_item
--   stamina_recovery        (c0, id  5, cat 0)   restore_pool
--   arrow_protection        (c0, id 12, cat 2)   apply_status(arrow_protection)
--   defense_shield          (c1, id  9, cat 2)   apply_status(defense_shield)
--   great_heal              (c2, id  4, cat 0)   heal
--   great_stamina_recovery  (c2, id  6, cat 0)   restore_pool
--   magic_protection        (c3, id 11, cat 2)   apply_status(magic_protection)
--   cure                    (c3, id 33, cat 0)   remove_status(poison)
--   greater_defense_shield  (c4, id 10, cat 2)   apply_status(greater_defense_shield)
--   cancellation            (c8, id 34, cat 1)   remove_status x4 (the four wards)
--
-- THE OTHER TWENTY-THREE STAY 0, and every one of them carries a `damage` outcome except the two
-- poisons, which are out on the user's explicit ruling that a damage-over-time rider counts as damage:
--
--   magic_missile, energy_bolt, fire_ball, fire_strike, lightning_arrow, tremor, triple_energy_bolt,
--   lightning, mass_lightning_arrow, lightning_bolt, chill_wind, mass_fire_strike, energy_strike,
--   ice_strike, lightning_strike, bloody_shock_wave, mass_chill_wind, blizzard, mass_ice_strike,
--   meteor_strike, mass_magic_missile          -- all carry at least one `damage` outcome
--   poison, mass_poison                        -- no `damage` outcome; damage rides the status (sect. 1)
--
-- THE FIVE CHILL SPELLS ARE 0 AND NOT A JUDGEMENT CALL. chill_wind, ice_strike, mass_chill_wind,
-- blizzard and mass_ice_strike each apply `chilled`, which is a pure slow (`speed_modifier_factor`
-- 0.667, no tick, no damage floor) - but every one of them ALSO carries a `damage` outcome alongside it,
-- so they are refused for the damage and the chill never has to be ruled on. If a chill-only spell is
-- ever authored it is a genuine question for the user, not a precedent this file has set.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. WHY ALL ELEVEN AND NOT ONLY CANCELLATION, WHICH IS THE ONLY ONE THE GATE CAN REACH TODAY.
--
-- The gate is `if (spell->category == offensive)` (world_runtime.cpp:4900). Of the eleven, TEN are
-- category 0 (support) or 2 (buff), which that branch never examines - so their flag is inert on the day
-- it is written, and only `cancellation` (category 1, no damage) changes any outcome at all.
--
-- THEY ARE FLAGGED ANYWAY BECAUSE THE COLUMN DESCRIBES THE SPELL, NOT TODAY'S GATE PLACEMENT. Seeding
-- only Cancellation would encode the current `category` test into the data, so that widening the gate
-- later - or splitting `category`, which 0079 section 5 already showed this spell wants - would silently
-- start refusing Heal in town with nothing in the row to explain it. And leaving `heal` at 0 is not
-- neutral: 0 is a positive statement that a heal is refused in a safe zone, which is false about Heal
-- whether or not anything reads it yet.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. IT CHANGES NOTHING IN PLAY TODAY, AND THAT IS SAID HERE RATHER THAN LEFT FOR A LATER READER TO
-- WONDER ABOUT. This migration is authored AHEAD of the content that needs it.
--
-- RE-MEASURED ON THE LIVE DATABASE FOR THIS FILE, not inherited from 0068's note: all 79 rows in
-- world.db `maps` carry `damage_allowed = 1` (79 of 79, one distinct value), and the byte scan of the
-- attributes plane of all 79 compiled maps in bin/server/maps - 3,122,376 tiles - found ZERO carrying the
-- nodamage (0x08) bit. So no no-damage zone exists, the gate is unreachable content, and this column
-- cannot change a single cast until a map authors the flag.
--
-- That is the right order to build it in. The alternative is discovering on the day a town is first
-- flagged that eleven spells need a data pass before the town works, which is the same shape of fault as
-- shipping a gate with no data behind it.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. WHAT IS DELIBERATELY NOT IN THIS FILE. THE SERVER DOES NOT READ THIS COLUMN YET, and that half is
-- queued behind the targeting work rather than attempted here - src/** belongs to the server agent.
--
-- THE READ IT WANTS IS AN EXCEPTION TO GATE 7, NOT A REPLACEMENT FOR `category`. The gate becomes
-- "offensive AND NOT castable_in_no_damage_zone"; the permission gates at 4931 (cast time, entity-aimed)
-- and 7224 (per victim) and the criminal consequences of an offensive cast are NOT touched by this flag -
-- all three are separately guarded on `category`. Cancellation must stay offensive - the
-- user confirmed in 0079 that stripping an enemy's wards is the correct behaviour and it is the
-- offensive category that makes that ask permission - so this column exempts it from the ZONE only.
-- Until that read lands, a world.db carrying this column behaves exactly as one without it:
-- spell_service.cpp:514 loads `spells` with `world.select("spells", {}, {})` into a record map and reads
-- named cells, so an unread column is ignored and an absent one is already handled defensively.
--
-- THE LOADER WARNING HARD RULE 9 REQUIRES IS NOT BUILT HERE EITHER, and it is the standing cost of
-- choosing an explicit column over a derived one: the flag and the outcomes can now DISAGREE. A spell
-- carrying a `damage` outcome and `castable_in_no_damage_zone = 1` is a configuration fault - it is the
-- authoring mistake this whole file's default exists to make unlikely, and no CHECK can catch it,
-- because SQLite cannot see the outcome set from the spell row's constraint. Per hard rule 9
-- (design/decisions/hard-rules.md, 2026-09-07) the loader must name the ROW and the OFFENDING VALUE at
-- `warning`, and disable the specific thing - and the specific thing to disable is THE FLAG, not the
-- spell: fall back to 0 (refused), because section 2's asymmetry applies just as hard to a
-- misconfiguration as to a forgotten one. This is recorded for the server agent to inherit; it is not
-- built here.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. RE-RUNNABLE, WITH ONE HONEST EXCEPTION THAT IS TRUE OF EVERY ADD COLUMN IN THIS TREE. The UPDATE is
-- keyed on spell names and writes a constant, so it converges from any starting state and a second
-- application is a no-op. `ALTER TABLE ... ADD COLUMN` is not itself idempotent - a re-run raises
-- "duplicate column name" - but a migration file is applied exactly once per database, guarded by
-- `schema_migrations` and `PRAGMA user_version`, and this is the same form 0066 and 0073 used to add
-- their columns. The ADD is legal as written under SQLite's ADD COLUMN restrictions: NOT NULL with a
-- non-null literal default, no PRIMARY KEY or UNIQUE, no foreign key, and a CHECK that the default
-- satisfies - verified by applying this file to a copy of the live world.db before it was committed.

-- ---------------------------------------------------------------------------------------------------
-- THE COLUMN. Sections 1 and 2. 0 = the no-damage zone refuses this spell; 1 = it does not.

ALTER TABLE spells ADD COLUMN castable_in_no_damage_zone INTEGER NOT NULL DEFAULT 0
	CHECK (castable_in_no_damage_zone IN (0, 1));

-- ---------------------------------------------------------------------------------------------------
-- THE ELEVEN. Section 3. Keyed on `spell_name` rather than on id: the names are the stable handle a
-- migration reads back, and every one of these rows was seeded by name in 0055 / 0059 / 0061 / 0068.
-- Written as one statement rather than eleven so that the SET of exemptions is visible in one place -
-- this list IS the ruling, and a reader must be able to see all of it without assembling it.

UPDATE spells
SET castable_in_no_damage_zone = 1
WHERE spell_name IN (
	'heal',                    -- heal
	'great_heal',              -- heal
	'cure',                    -- remove_status(poison)
	'stamina_recovery',        -- restore_pool
	'great_stamina_recovery',  -- restore_pool
	'create_food',             -- create_item x2
	'defense_shield',          -- apply_status, ward
	'greater_defense_shield',  -- apply_status, ward
	'magic_protection',        -- apply_status, ward
	'arrow_protection',        -- apply_status, ward
	'cancellation'             -- remove_status x4; the offensive one, and the reason this file exists
);
