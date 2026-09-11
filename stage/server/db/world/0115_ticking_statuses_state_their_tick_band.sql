-- release: 0.1.2-alpha
-- world.db schema v115: A TICKING STATUS SAYS WHAT IT TICKS FOR.
-- Poison and Burn told their victim how long was left and never how hard they bite. This file writes the two
-- status-bar names of design/plans/spells.md 4.78 into the two descriptions they bind in, and nothing else.
--
-- WHY. 0114 section 4 reported that a status description could not carry a rider's figure. The status bar
-- wove four names - {remaining}, {defense_bonus}, {magic_protection_pct}, {stacks} - and none is a magnitude,
-- nor could a catalogue column be one: the figure belongs to the INSTANCE, since one poison lands at 12 from
-- Poison and at 18 from Cloud Kill, each scaled by its own caster. The user: "We should probably add it, if it
-- is needed." It is needed for a status that ticks, and 4.78 is the contract the PM set for it:
--
--   active_status_entry   appends int32 magnitude (applied, already stat-scaled; 0 = none)
--                         and uint32 tick_ms (0 = not periodic)
--   the status tooltip    binds {tick_min} (always 1) and {tick_max} (= magnitude) only when both fields
--                         are above 0; otherwise neither binds and each prints raw
--
-- The band is the one BEFORE the victim's wards, which act at tick time: the tooltip describes the status,
-- not the ward.
--
-- WHAT MOVES, AND NOTHING ELSE DOES. One table, two rows. No status row, no outcome row, no spell text, and
-- no table, column or index is created, dropped or retyped.
--
--   localization   enUS status_effect.poison.description, status_effect.burn.description   (sections 1, 2)
--
-- Read from a checkpointed copy of the live database at schema 114; every figure below was re-derived from
-- the migrated copy rather than restated.
--
-- DEPLOY HAZARD: THIS FILE SHIPS IN THE SAME DEPLOY AS THE SERVER THAT SENDS THE TWO FIELDS AND THE CLIENT
-- THAT BINDS THE TWO NAMES. Under the binaries before them the status bar binds only its four old names, and
-- both descriptions print {tick_min} and {tick_max} as raw braces.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. WHICH STATUSES TICK WITH A MAGNITUDE: POISON AND BURN, AND NO OTHER.
--
-- A live status comes due when its tick interval is above 0, and takes health when its magnitude is above 0
-- (world_runtime::tick_status_effects). The interval is the applying row's own tick_ms, or the status's
-- default_tick_ms where the row's is 0. Of the 18 statuses two carry a default_tick_ms, and no apply_status
-- row anywhere sets a tick_ms of its own, so no third status can tick:
--
--   6 poison   default_tick_ms 1000   damage_floor_hp 1   reapply_policy 2 (overwrite)
--   7 burn     default_tick_ms 1000   damage_floor_hp 0   reapply_policy 2 (overwrite)
--
-- EVERY SOURCE, CAST OR FIELD. Only an apply_status outcome (kind 6) applies a status - the two call sites of
-- world_runtime::apply_status are the cast resolver and the field tick - and spell_outcomes is the only table
-- that can name one to apply. Eight rows apply these two, every one Magic-scaled at 0.33333%/pt from floor 0
-- with no bonus, lasting 8000 ms with tick_ms 0. Magnitude is shown min-max:
--
--   poison   cast   set 31 poison            o1  12-12    field   set 43 poison_cloud_payload  o1  12-12
--            cast   set 32 mass_poison       o1  18-18    field   set 46 cloud_kill_payload    o1  18-18
--   burn     cast   set 16 mass_fire_strike  o3  10-10    field   set 41 fire_wall_payload     o2  10-10
--            cast   set 23 meteor_strike     o2  10-10    field   set 42 fire_field_payload    o2  10-10
--
-- So every source clears both halves of the contract. Its magnitude_max is above 0 - the gate both resolvers
-- roll behind - and so is its magnitude_min, so no source's ROLL is ever 0, and a non-negative rate only
-- scales a roll up. And every source ticks, at 1000 ms.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE TWO TEXTS.
--
-- Each gains the band where it already spoke of the bite, in the shape 0114 gave every rider - "<min> to
-- <max> a second" - so a victim reads on the status bar the shape the caster read in the spell book. The
-- second sentence of each is 0109's approved Phase 1 wording, kept verbatim, and neither text grows a
-- sentence.
--
--   poison   "Venom bites again every second." -> "Venom takes {tick_min} to {tick_max} a second."
--            "It will bring a body to the edge and never past it." stays: poison's damage_floor_hp is 1.
--   burn     "Fire has taken hold and bites again every second." -> "Fire takes {tick_min} to {tick_max} a
--            second." The image stood between the reader and the only figure the text carries, which Phase 1
--            bars, and the name "Burning" already says it. "Unlike a venom it will not stop short." stays:
--            burn's damage_floor_hp is 0, and its ticks kill.
--
-- The two first sentences now share one shape, which is what lets burn's second read as the contrast it is.
--
-- TRUE AT EVERY MAGNITUDE A SOURCE CAN APPLY. A tick rolls [1, magnitude] (status_tick_roll_min), so
-- "{tick_min} to {tick_max}" is the tick's own range at any magnitude. At Magic 10 / 100 / 200 the top is 12 /
-- 16 / 20 for poison from Poison or Poison Cloud, 19 / 24 / 30 from Mass Poison or Cloud Kill, and 10 / 13 /
-- 17 for burn from any of its four. Below them it stays true: a graze that lands a magnitude of 1 reads "1 to
-- 1 a second", which is what it does. It is the band before poison's floor, which the second sentence states,
-- and before any ward.
--
-- "A SECOND" IS PROSE, AS IT WAS. No status name carries a cadence (0078 refused {tick_interval} as "a
-- transform, not a column"), and the guard refuses the file unless every source ticks at 1000 ms.
--
-- NO DURATION. The status icon's countdown ring carries it, and {remaining} would restate the ring (Phase 1).
--
-- ---------------------------------------------------------------------------------------------------
-- 3. WHERE A MAGNITUDE OF 0 CAN STILL LAND: REPORTED, NOT WORKED AROUND.
--
-- No row applies either status at 0, and the guard proves it. The cast path can still land one. It grazes a
-- rider's magnitude by the victim's share of the tile, rounded to nearest with no floor (spells.md 4.4b;
-- `paid` in world_runtime's cast resolver, at authoring time), so a victim whose share rounds the roll to 0 -
-- a share under 5% for a burn of 10 - takes the status at magnitude 0. It never ticks, and its tooltip prints
-- {tick_min} and {tick_max} raw, which is the contract doing what it says. Both statuses overwrite on reapply,
-- so such a landing also zeroes a live one. The field path does not graze a rider. No text can repair this
-- and none tries: it is the server's to rule on.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. RE-RUNNABLE, ONE GUARD, AND NO INDEX.
--
-- Both statements are UPDATEs keyed on (key, locale) that write a constant, so a second application writes
-- identical rows, and a fresh 0001..0115 replay converges on the live-migrated database.
--
-- THE GUARD is 0112's device, as 0114 used it: a TEMP table whose CHECKs refuse a wrong outcome, created and
-- dropped inside the runner's transaction, so a wrong count rolls the whole file back and the runner refuses
-- to boot. Seven counts:
--
--   both descriptions exist;
--   both quote {tick_min} and {tick_max};
--   no localization row, of any key or locale, quotes either name unless it is the description of a status
--   they bind on from every source: a default_tick_ms above 0, at least one apply_status row, and no
--   apply_status row whose interval comes out at 0, whose magnitude_min or magnitude_max is not above 0,
--   whose magnitude_min exceeds its magnitude_max, whose bonus could take the lowest roll to 0, or whose
--   rate is negative;
--   poison and burn are each such a status;
--   eight rows apply them;
--   all eight tick at 1000 ms, which is what "a second" says;
--   and poison's floor is at least 1 while burn's is 0, which is what the second sentences say.
--
-- No index: the server loads `localization` whole at boot.
--
-- ===================================================================================================

-- ---------------------------------------------------------------------------------------------------
-- 1. THE TWO TEXTS. Header sections 1 and 2. Scoped to enUS, the 0110 form.

UPDATE localization SET text = 'Venom takes {tick_min} to {tick_max} a second. It will bring a body to the edge and never past it.'
	WHERE key = 'status_effect.poison.description' AND locale = 'enUS';

UPDATE localization SET text = 'Fire takes {tick_min} to {tick_max} a second. Unlike a venom it will not stop short.'
	WHERE key = 'status_effect.burn.description' AND locale = 'enUS';

-- ---------------------------------------------------------------------------------------------------
-- 2. THE GUARD. Header section 4. Seven counts, each refused by name if it is wrong.

CREATE TEMP TABLE migration_0115_guard (
	descriptions_present INTEGER NOT NULL
		CONSTRAINT both_descriptions_must_exist CHECK (descriptions_present = 2),
	descriptions_quoting_the_band INTEGER NOT NULL
		CONSTRAINT both_descriptions_must_quote_tick_min_and_tick_max CHECK (descriptions_quoting_the_band = 2),
	names_out_of_reach INTEGER NOT NULL
		CONSTRAINT no_text_may_quote_a_tick_name_where_it_cannot_bind CHECK (names_out_of_reach = 0),
	statuses_that_bind INTEGER NOT NULL
		CONSTRAINT poison_and_burn_must_each_bind_from_every_source CHECK (statuses_that_bind = 2),
	sources_present INTEGER NOT NULL
		CONSTRAINT eight_rows_must_apply_poison_or_burn CHECK (sources_present = 8),
	sources_ticking_each_second INTEGER NOT NULL
		CONSTRAINT every_source_must_tick_at_1000_ms CHECK (sources_ticking_each_second = 8),
	floors_as_written INTEGER NOT NULL
		CONSTRAINT poison_must_stop_at_the_edge_and_burn_must_not CHECK (floors_as_written = 2)
);

-- `binding` is every status the two names bind on from every source (header section 4). Written once, read
-- twice: by the reach count and by the poison-and-burn count.
WITH binding AS (
	SELECT ticking.id, ticking.internal_name FROM status_effects AS ticking
	WHERE ticking.default_tick_ms > 0
	  AND EXISTS (SELECT 1 FROM spell_outcomes AS source
	              WHERE source.kind = 6                 -- apply_status
	                AND source.status_effect_id = ticking.id)
	  AND NOT EXISTS (SELECT 1 FROM spell_outcomes AS source
	                  WHERE source.kind = 6
	                    AND source.status_effect_id = ticking.id
	                    AND ((CASE WHEN source.tick_ms > 0 THEN source.tick_ms ELSE ticking.default_tick_ms END) <= 0
	                         OR source.magnitude_min <= 0
	                         OR source.magnitude_max <= 0
	                         OR source.magnitude_min > source.magnitude_max
	                         OR source.magnitude_min + source.magnitude_bonus <= 0
	                         OR source.scale_percent_per < 0))
)
INSERT INTO migration_0115_guard (descriptions_present, descriptions_quoting_the_band, names_out_of_reach,
                                  statuses_that_bind, sources_present, sources_ticking_each_second,
                                  floors_as_written)
SELECT
	(SELECT count(*) FROM localization
	 WHERE locale = 'enUS'
	   AND key IN ('status_effect.poison.description', 'status_effect.burn.description')),
	(SELECT count(*) FROM localization
	 WHERE locale = 'enUS'
	   AND key IN ('status_effect.poison.description', 'status_effect.burn.description')
	   AND instr(text, '{tick_min}') > 0
	   AND instr(text, '{tick_max}') > 0),
	(SELECT count(*) FROM localization
	 WHERE (instr(text, '{tick_min}') > 0 OR instr(text, '{tick_max}') > 0)
	   AND key NOT IN (SELECT 'status_effect.' || internal_name || '.description' FROM binding)),
	(SELECT count(*) FROM binding WHERE internal_name IN ('poison', 'burn')),
	(SELECT count(*) FROM spell_outcomes AS source
	 JOIN status_effects AS ticking ON ticking.id = source.status_effect_id
	 WHERE source.kind = 6
	   AND ticking.internal_name IN ('poison', 'burn')),
	(SELECT count(*) FROM spell_outcomes AS source
	 JOIN status_effects AS ticking ON ticking.id = source.status_effect_id
	 WHERE source.kind = 6
	   AND ticking.internal_name IN ('poison', 'burn')
	   AND (CASE WHEN source.tick_ms > 0 THEN source.tick_ms ELSE ticking.default_tick_ms END) = 1000),
	(SELECT count(*) FROM status_effects
	 WHERE (internal_name = 'poison' AND damage_floor_hp >= 1)
	    OR (internal_name = 'burn' AND damage_floor_hp = 0));
DROP TABLE temp.migration_0115_guard;
