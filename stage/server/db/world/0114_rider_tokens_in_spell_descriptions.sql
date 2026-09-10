-- release: 0.1.2-alpha
-- world.db schema v114: THE RIDER NUMBERS REACH THE TEXT.
-- Eight spells land a status that ticks, and until the stat-scaled tooltip no description could say how hard
-- it bites or for how long. This file writes the new tokens into the eight rows they now bind in, and nothing
-- else.
--
-- WHY. 0113 section 6 reported the gap instead of inventing around it. The spell book bound six names; none
-- carried a status's magnitude, and none reached a rider on a field's payload set. So the four fields said the
-- rider happens and never how hard or for how long, Poison and Mass Poison gave a duration with no bite, and
-- Mass Fire Strike and Meteor Strike said a target burns on and gave no figure. The server has since closed
-- both halves (design/plans/spells.md 4.74). The contract is the block above the tooltip fields of
-- spell_cache_row in src/shared/net/protocol.h; the projection is load_spells in
-- src/shared/net/cache_service.cpp; the arithmetic is src/shared/game/spell_magnitude.h.
--
-- WHAT MOVES, AND NOTHING ELSE DOES. One table, eight rows. No outcome row, no status row, no other spell, and
-- no table, column or index is created, dropped or retyped.
--
--   localization   enUS descriptions of poison, mass_poison, mass_fire_strike, meteor_strike,
--                  poison_cloud, cloud_kill, fire_wall, fire_field                          (sections 1, 2)
--
-- Read from a checkpointed copy of the live database at schema 113; every figure below was re-derived from the
-- migrated copy rather than restated.
--
-- DEPLOY HAZARD: THIS FILE SHIPS IN THE SAME DEPLOY AS THE SERVER AND CLIENT THAT BIND THE NEW NAMES. Under the
-- binaries before them the book binds only the six old names, and all eight descriptions print
-- {status_tick_min}, {field_status_duration} and their siblings as raw braces.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE VOCABULARY AFTER 4.74, AND WHICH NAMES CAN BIND ON THE EIGHT.
--
-- The book binds eleven names. A pair binds only when the READER'S computed top is above 0, a duration only
-- when it is above 0, and a name that does not bind prints verbatim.
--
--   {damage_min} {damage_max}                        own set, first damage / heal / restore / drain row
--   {status_duration}                                own set, first apply_status row's duration_ms
--   {status_tick_min} {status_tick_max}              that row's magnitude, only when its status ticks    NEW
--   {field_duration}                                 the place_field row's own duration_ms (the lifetime)
--   {field_damage_min} {field_damage_max}            payload set, first damage / heal / restore / drain row
--   {field_status_duration}                          payload set, first apply_status row's duration_ms   NEW
--   {field_status_tick_min} {field_status_tick_max}  that row's magnitude, only when its status ticks    NEW
--
-- Two old names changed meaning with it: {damage_*} and {field_damage_*} are now scaled by the reader's own
-- stat. A tick band's bottom is always 1, because a ticking status rolls [1, magnitude] each tick, the
-- magnitude having been scaled once when the status landed.
--
-- MEASURED ON THE EIGHT, through a replica of that projection and of the client's binding:
--
--   poison, mass_poison        own set: o1 poison 12 / 18, 8000 ms
--                              binds {status_duration} {status_tick_*}
--   mass_fire_strike           own set: o1 o2 damage 16-33, o3 burn 10, 8000 ms
--   meteor_strike              own set: o1 damage 67-118, o2 burn 10, 8000 ms
--                              binds {damage_*} {status_duration} {status_tick_*}
--   poison_cloud, cloud_kill   own set: o1 place_field 30000 ms; payload 43 / 46: o1 poison 12 / 18, 8000 ms
--                              binds {field_duration} {field_status_duration} {field_status_tick_*}
--   fire_wall, fire_field      own set: o1 place_field 30000 ms; payload 41 / 42: o1 damage 1-6, o2 burn 10,
--                              8000 ms
--                              binds {field_duration} {field_damage_*} {field_status_duration}
--                              {field_status_tick_*}
--
-- AND WHAT CANNOT, SO IS NOT WRITTEN: no {status_*} on a field, whose own set holds only its place_field row; no
-- {field_*} on a cast, which places nothing; no {damage_*} on either poison or on any field; no {field_damage_*}
-- on either cloud, whose payload lost its damage row in 0113. The guard refuses every one.
--
-- THE READER'S OWN NUMBERS, for scale. Every rider here is Magic-scaled at 0.33333%/pt from floor 0 with no
-- bonus, so the top of one tick at Magic 10 / 100 / 200 is:
--
--     poison from Poison and Poison Cloud         12 / 16 / 20
--     poison from Mass Poison and Cloud Kill      19 / 24 / 30
--     burn from both strikes and both fields      10 / 13 / 17
--
-- For comparison, a fire field's direct strike reads 1-6 / 1-8 / 2-10 a second at the same three.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE EIGHT TEXTS: ONE SHAPE FOR EVERY RIDER.
--
-- Every rider is quoted as "<min> to <max> a second for <duration>", so a player learns one shape and reads it
-- everywhere: Poison at Magic 100 "takes 1 to 16 a second for 8 seconds". Each text keeps its approved Phase 1
-- wording (design/plans/spells.md section 8) and gains the figures where it already speaks of the rider. None
-- grows past three sentences.
--
--   poison            "bites once a second for" -> "takes {status_tick_*} a second for". The cadence was already
--                     prose; the bite is new.
--   mass_poison       ", over the same {status_duration}" -> ": {status_tick_*} a second for {status_duration}".
--                     "The same" compared two durations and held only while Poison's and Mass Poison's agree;
--                     the figure now stands alone. "A fouler venom than the lesser art brews" stays - it is 18
--                     against 12, 0113 section 6's comparative - and now has the numbers beside it.
--   mass_fire_strike  "goes on burning" gains the band and duration, before "and burning kills".
--   meteor_strike     "burns on" gains the band and duration, before "and burning kills".
--   poison_cloud      a new middle sentence carries the venom's band and duration together with the edge
--                     clause it qualifies; safe attack mode becomes its own sentence.
--   cloud_kill        the same shape, and "for all its name" stays with the clause it corrects.
--   fire_wall         "takes {field_damage_*} a second and catches fire" gains the burn's band and duration.
--   fire_field        the same. On both, "its own caster included" moves up beside "whatever stands in it",
--                     where it cannot be misread as qualifying the burn; safe attack mode becomes its own
--                     sentence, as on the clouds.
--
-- THE TWO STRIKES DID NOT HIDE THEIR BURN. 0109's texts already say "goes on burning, and burning kills" and
-- "burns on, and burning kills": the rider and its cost were stated. What they could not state was a figure,
-- and a figure is all this file adds to them.
--
-- A FIELD'S RIDER DURATION IS ONE APPLICATION'S. A field re-applies its rider every tick, and poison and burn
-- both overwrite on reapply (`reapply_policy` 2), so the venom or the flame runs {field_status_duration} past
-- the last tick that reached a body - in practice, past stepping out. The texts quote the column and leave the
-- renewal to the reader. A sentence about the reapply policy would interpret a column that no later edit to it
-- would correct, which is the editorial claim about a duration that Phase 1 bars.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. "A SECOND" IS STILL PROSE, AND IT WAS RE-MEASURED FOR EVERY RIDER IT NOW DESCRIBES.
--
-- The cadence does not ride the wire - 0078 refused a {tick_interval} token as "a transform, not a column" -
-- so each text states it in words. All eight riders carry `tick_ms` 0 and so tick at their status's
-- `default_tick_ms`: 1000 for poison (6) and for burn (7). The four placing rows' own `tick_ms` is 1000, as
-- 0110 and 0113 measured. The guard refuses the file if any rider would tick at anything but 1000 ms.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE STATUSES' OWN DESCRIPTIONS ARE NOT TOUCHED, AND COULD NOT CARRY THESE FIGURES TODAY.
--
-- `status_effect.poison.description` and `status_effect.burn.description` say each bites every second and not
-- how hard. They are woven by the status bar, whose vocabulary is four names - {remaining}, {defense_bonus},
-- {magic_protection_pct}, {stacks} (src/client/status_icon_bar.cpp) - and none is a magnitude. Nor is the
-- figure a property of the status: one poison lands at 12 from Poison and 18 from Cloud Kill, each scaled by
-- its own caster, so it would have to travel per instance with the status itself. That is a packet change for
-- server and client, reported rather than written here.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. RE-RUNNABLE, ONE GUARD, AND NO INDEX.
--
-- Every statement is an UPDATE keyed on (key, locale), so a second application writes identical rows, and a
-- fresh 0001..0114 replay converges on the live-migrated database.
--
-- THE GUARD is 0112's device: a TEMP table whose CHECKs refuse a wrong outcome, created and dropped inside the
-- runner's transaction, so a wrong count rolls the whole file back and the runner refuses to boot. Six counts:
--
--   the eight descriptions exist;
--   the four casts each quote {status_duration}, {status_tick_min} and {status_tick_max};
--   the four fields each quote {field_status_duration}, {field_status_tick_min} and {field_status_tick_max};
--   no description quotes a name section 1 says cannot bind on it;
--   each of the eight rider sets - the four casts' own and the four fields' payloads - holds exactly one
--   apply_status row, so "first" names one row;
--   and each of those rows names a catalogued status, lasts longer than 0, carries a magnitude whose top stays
--   above 0 at any stat (magnitude_max and magnitude_max + magnitude_bonus above 0, a rate never negative), and
--   ticks at 1000 ms. Those are the projection's own gates, so every name the texts quote binds for any reader.
--
-- No index: the server loads `localization` whole at boot.
--
-- ===================================================================================================

-- ---------------------------------------------------------------------------------------------------
-- 1. THE FOUR CASTS. Header sections 1 and 2. Scoped to enUS, the 0110 form.

UPDATE localization SET text = 'Venom that takes {status_tick_min} to {status_tick_max} a second for {status_duration}. It brings a body to the edge and never past it.'
	WHERE key = 'spell.poison.description' AND locale = 'enUS';

UPDATE localization SET text = 'A fouler venom than the lesser art brews: {status_tick_min} to {status_tick_max} a second for {status_duration}. It still takes one body at a time, and still stops short of killing.'
	WHERE key = 'spell.mass_poison.description' AND locale = 'enUS';

UPDATE localization SET text = 'A pillar of fire on one foe for {damage_min} to {damage_max} damage, scattering more around them. What it touches goes on burning, {status_tick_min} to {status_tick_max} a second for {status_duration}, and burning kills.'
	WHERE key = 'spell.mass_fire_strike.description' AND locale = 'enUS';

UPDATE localization SET text = 'A burning stone falls on the chosen ground for {damage_min} to {damage_max} damage, half as much around it. What it catches burns on, {status_tick_min} to {status_tick_max} a second for {status_duration}, and burning kills.'
	WHERE key = 'spell.meteor_strike.description' AND locale = 'enUS';

-- ---------------------------------------------------------------------------------------------------
-- 2. THE FOUR FIELDS. Header sections 1 and 2.

UPDATE localization SET text = 'A green fog over the chosen ground for {field_duration}, poisoning whatever stands in it - its own caster included. The venom takes {field_status_tick_min} to {field_status_tick_max} a second for {field_status_duration}, bringing a body to the edge and never past it. Safe attack mode forbids placing it.'
	WHERE key = 'spell.poison_cloud.description' AND locale = 'enUS';

UPDATE localization SET text = 'A fouler fog than Poison Cloud over the chosen ground for {field_duration}, poisoning whatever stands in it - its own caster included. The venom takes {field_status_tick_min} to {field_status_tick_max} a second for {field_status_duration} and, for all its name, brings a body to the edge and never past it. Safe attack mode forbids placing it.'
	WHERE key = 'spell.cloud_kill.description' AND locale = 'enUS';

UPDATE localization SET text = 'A wall of flame across the chosen ground, square to the way you cast it, for {field_duration}. Whatever stands in it - its own caster included - takes {field_damage_min} to {field_damage_max} a second and catches fire, burning {field_status_tick_min} to {field_status_tick_max} a second for {field_status_duration}. Safe attack mode forbids placing it.'
	WHERE key = 'spell.fire_wall.description' AND locale = 'enUS';

UPDATE localization SET text = 'Sets the chosen ground alight in every direction for {field_duration}. Whatever stands in it - its own caster included - takes {field_damage_min} to {field_damage_max} a second and catches fire, burning {field_status_tick_min} to {field_status_tick_max} a second for {field_status_duration}. Safe attack mode forbids placing it.'
	WHERE key = 'spell.fire_field.description' AND locale = 'enUS';

-- ---------------------------------------------------------------------------------------------------
-- 3. THE GUARD. Header section 5. Six counts, each refused by name if it is wrong.

CREATE TEMP TABLE migration_0114_guard (
	descriptions_present INTEGER NOT NULL
		CONSTRAINT all_eight_descriptions_must_exist CHECK (descriptions_present = 8),
	casts_quoting_their_rider INTEGER NOT NULL
		CONSTRAINT each_cast_must_quote_its_rider_duration_and_band CHECK (casts_quoting_their_rider = 4),
	fields_quoting_their_rider INTEGER NOT NULL
		CONSTRAINT each_field_must_quote_its_rider_duration_and_band CHECK (fields_quoting_their_rider = 4),
	names_out_of_reach INTEGER NOT NULL
		CONSTRAINT no_description_may_quote_a_name_that_cannot_bind_on_it CHECK (names_out_of_reach = 0),
	status_rows_in_the_rider_sets INTEGER NOT NULL
		CONSTRAINT each_rider_set_must_hold_exactly_one_status_row CHECK (status_rows_in_the_rider_sets = 8),
	rider_sets_that_bind_each_second INTEGER NOT NULL
		CONSTRAINT every_rider_must_bind_and_tick_at_1000_ms CHECK (rider_sets_that_bind_each_second = 8)
);
INSERT INTO migration_0114_guard (descriptions_present, casts_quoting_their_rider, fields_quoting_their_rider,
                                  names_out_of_reach, status_rows_in_the_rider_sets,
                                  rider_sets_that_bind_each_second)
SELECT
	(SELECT count(*) FROM localization
	 WHERE locale = 'enUS'
	   AND key IN ('spell.poison.description', 'spell.mass_poison.description',
	               'spell.mass_fire_strike.description', 'spell.meteor_strike.description',
	               'spell.poison_cloud.description', 'spell.cloud_kill.description',
	               'spell.fire_wall.description', 'spell.fire_field.description')),
	(SELECT count(*) FROM localization
	 WHERE locale = 'enUS'
	   AND key IN ('spell.poison.description', 'spell.mass_poison.description',
	               'spell.mass_fire_strike.description', 'spell.meteor_strike.description')
	   AND instr(text, '{status_duration}') > 0
	   AND instr(text, '{status_tick_min}') > 0
	   AND instr(text, '{status_tick_max}') > 0),
	(SELECT count(*) FROM localization
	 WHERE locale = 'enUS'
	   AND key IN ('spell.poison_cloud.description', 'spell.cloud_kill.description',
	               'spell.fire_wall.description', 'spell.fire_field.description')
	   AND instr(text, '{field_status_duration}') > 0
	   AND instr(text, '{field_status_tick_min}') > 0
	   AND instr(text, '{field_status_tick_max}') > 0),
	(SELECT count(*) FROM localization
	 WHERE locale = 'enUS'
	   AND ((key IN ('spell.poison.description', 'spell.mass_poison.description',
	                 'spell.mass_fire_strike.description', 'spell.meteor_strike.description')
	         AND instr(text, '{field_') > 0)
	     OR (key IN ('spell.poison_cloud.description', 'spell.cloud_kill.description',
	                 'spell.fire_wall.description', 'spell.fire_field.description')
	         AND (instr(text, '{status_') > 0 OR instr(text, '{damage_') > 0))
	     OR (key IN ('spell.poison.description', 'spell.mass_poison.description')
	         AND instr(text, '{damage_') > 0)
	     OR (key IN ('spell.poison_cloud.description', 'spell.cloud_kill.description')
	         AND instr(text, '{field_damage_') > 0))),
	(SELECT count(*) FROM spell_outcomes
	 WHERE kind = 6                   -- apply_status
	   AND set_id IN (SELECT outcome_set_id FROM spells
	                  WHERE spell_name IN ('poison', 'mass_poison', 'mass_fire_strike', 'meteor_strike')
	                  UNION
	                  SELECT placing.field_outcome_set_id FROM spell_outcomes AS placing
	                  JOIN spells ON spells.outcome_set_id = placing.set_id
	                  WHERE spells.spell_name IN ('poison_cloud', 'cloud_kill', 'fire_wall', 'fire_field')
	                    AND placing.kind = 12)),     -- place_field
	(SELECT count(DISTINCT rider.set_id) FROM spell_outcomes AS rider
	 JOIN status_effects ON status_effects.id = rider.status_effect_id
	 WHERE rider.kind = 6
	   AND rider.duration_ms > 0
	   AND rider.magnitude_max > 0
	   AND rider.magnitude_max + rider.magnitude_bonus > 0
	   AND rider.scale_percent_per >= 0
	   AND (CASE WHEN rider.tick_ms > 0 THEN rider.tick_ms ELSE status_effects.default_tick_ms END) = 1000
	   AND rider.set_id IN (SELECT outcome_set_id FROM spells
	                        WHERE spell_name IN ('poison', 'mass_poison', 'mass_fire_strike', 'meteor_strike')
	                        UNION
	                        SELECT placing.field_outcome_set_id FROM spell_outcomes AS placing
	                        JOIN spells ON spells.outcome_set_id = placing.set_id
	                        WHERE spells.spell_name IN ('poison_cloud', 'cloud_kill', 'fire_wall', 'fire_field')
	                          AND placing.kind = 12));
DROP TABLE temp.migration_0114_guard;
