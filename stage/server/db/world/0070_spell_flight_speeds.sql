-- release: 0.1.1-alpha
-- world.db schema v70: `spells.beat_step_ms` stops being one number shared by the whole catalogue and
-- becomes each travelling spell's OWN flight speed, derived from the speed its art already authors.
-- Ten spells move; the other twenty-four keep 40 and are named below with the reason they keep it.
--
-- WHY. design/plans/spells.md 4.33a: the ART is the specification for the look, and where the server and
-- the art must agree on a number, THE SERVER'S IS DERIVED FROM THE ART. For a spell whose projectile
-- crosses the ground, `beat_step_ms` is not a presentation preference - it IS the flight speed, because
-- the client has taken a wire-driven shot's speed from the server's beat deadline rather than from the
-- art's own `speed_tiles` since 4.44. So the art authors an intent the server was overriding.
--
-- THE DERIVATION, and it is the whole rule:
--
--   beat_step_ms = round(1000 / speed_tiles)
--
-- `speed_tiles` is tiles per second; `beat_step_ms` is milliseconds per tile. They are reciprocals, and
-- the rounding is to the nearest millisecond because the wire field is an integer.
--
-- ---------------------------------------------------------------------------------------------------
-- WHY ONLY TEN OF THIRTY-FOUR, AND HOW THE TEN WERE ESTABLISHED.
--
-- `beat_step_ms` does two unrelated jobs, which is the split 0066 identified when it created the column:
-- for a footprint spell it is a SWEEP CADENCE across many tiles, and for a single-shot spell it is the
-- ENTIRE arrival time of one projectile. The derivation above is only meaningful for the second job. A
-- sweep has no flight to be the speed of.
--
-- The client agent read the current `data/spells.json` (66 entries, inside stage/client/data/effects.hba,
-- which this side cannot open) and reported that ONLY ELEVEN ENTRIES CARRY A PROJECTILE THAT ACTUALLY
-- TRAVELS. Those eleven entries resolve to the ten spells below - eleven and not ten because
-- `mass_magic_volley` and `mass_magic_missile` are two entries for one spell, dealt with in its own
-- section further down. The remaining fifty-five entries author filler speeds (500.0 meaning "instant",
-- 60.0 as a bare default) which would derive a 2 ms or a 17 ms ramp for a spell with nothing in flight.
--
-- THAT REPORT WAS RE-DERIVED FROM THE ART ITSELF BEFORE THIS FILE WAS WRITTEN, not taken on trust, and
-- it holds exactly. Every speed quoted below was read back from the entries, and the eleven fall out of
-- a property rather than out of a judgement:
--
--   FIFTEEN of the 66 entries carry a `projectile` block at all. The other 51 have nothing in flight.
--   FOUR of those fifteen - blizzard, ice_strike, mass_ice_strike, meteor_strike - author
--     `spawn_point: "target"` with a `spawn_height` and a `fall_ms`. They FALL OUT OF THE SKY onto the
--     aim tile over a fixed 250-300 ms; they never cross the ground, their travel time is authored
--     directly as `fall_ms`, and all four carry `speed_tiles: 500.0` - the "instant" filler - which
--     confirms the art does not consult speed for them either.
--   THE REMAINING ELEVEN spawn at the caster and cross to the target. Those are the eleven.
--
-- So the discriminator is `spawn_point`, and it is decidable from the data rather than by eye. The four
-- sky-falling spells keep 40 for the same reason the other twenty keep it, and meteor_strike in
-- particular is NOT an oversight in this file: its fall is already timed by the art.
--
-- THAT READING WAS CROSS-CHECKED AGAINST THE LIVE CATALOGUE BEFORE THIS FILE WAS WRITTEN, and the two
-- agree exactly. Every one of the ten emits EXACTLY ONE DRAWING BEAT, which is the shape a flight time
-- requires and the shape a sweep cadence never has:
--
--   eight are target_kind 1 (entity-aimed) with ordinal 1 at emits_beats 1 and `target` 1 - one beat, on
--     the target itself. Five of those eight carry an ordinal 2 splash already at emits_beats 0 (0063 and
--     0069), so it adds no second picture.
--   two - energy_strike and mass_magic_missile - are target_kind 2 (ground-aimed) with ordinal 1 at
--     emits_beats 2, the single-at-aim mode 0069 introduced. One beat, at the clicked tile.
--
-- So for all ten, `reach * beat_step_ms` (world_runtime.cpp ~5376) is the time from cast to the one and
-- only impact. Nothing else in the catalogue has that property, which is why nothing else is touched.
--
-- ---------------------------------------------------------------------------------------------------
-- THE VALUES, AND WHAT EACH ONE CORRECTS. Flight times quoted at cast_range_tiles 13, which all ten share.
--
--   speed_tiles  step  spells                                              was 40, at 13 tiles: 520 ms
--   ----------   ----  -------------------------------------------------   -------------------------
--        20.0      50  fire_ball, fire_strike, mass_fire_strike             650 ms - now SLOWER by 25%
--        24.0      42  energy_bolt, magic_missile, triple_energy_bolt,      546 ms - barely moved
--                      mass_magic_missile
--        60.0      17  energy_strike, lightning_arrow,                      221 ms - now 2.4x FASTER
--                      mass_lightning_arrow
--
-- 0066 IS NOT BEING REVERSED, IT IS BEING FINISHED. That migration derived 40 from the bolt family's
-- authored 24.0 and then gave the number to all thirty-four spells, saying so plainly: it lowered a
-- shared constant and moved it into the catalogue "so it is authored per spell instead of shared by all
-- of them". The per-spell authoring is what had not happened yet. This file does it, and the bolt family
-- moving only 40 -> 42 is the evidence that 0066 picked a good number to generalise from - it just
-- generalised it over two families that author something else entirely.
--
-- THE LIGHTNING FAMILY IS THE REAL FIX. Its art authors 60 tiles per second and it has been flying at
-- 25. Lightning Arrow arriving in 221 ms instead of 520 ms is not a tuning nudge; it is the difference
-- between a lightning bolt and a thrown rock, and it is the fault this file exists to correct.
--
-- NO SERVER CHANGE IS REQUIRED AND NONE WAS REQUESTED. spell_service.cpp already reads the column as an
-- int and clamps it to [0, 65535] (`max_beat_offset_ms`, the width of `spell_beat.offset_ms`). Every
-- value here is between 17 and 50, so nothing clamps and no warning fires. This migration is data only.
--
-- ---------------------------------------------------------------------------------------------------
-- MASS MAGIC MISSILE TAKES 42 AND NOT 45, WHICH IS A DELIBERATE DEPARTURE FROM THE DERIVATION ABOVE.
-- Recorded in full because it is the one row in this file that a later reader could otherwise take as an
-- arithmetic slip.
--
-- The spell is `mass_magic_missile`, and its `display_id` is `mass_magic_volley` - the only row in the
-- catalogue whose display id differs from its spell name (verified against the live table; the other
-- thirty-three match). So the art the client actually plays for it is the `mass_magic_volley` entry, and
-- that entry authors 22.0, which derives 45.
--
-- Its whole family authors 24.0: energy_bolt, magic_missile and triple_energy_bolt all agree, and
-- spells.json ALSO carries a separate `mass_magic_missile` entry at 24.0 that this spell does not use.
-- A lone 22.0 among four 24.0s, on the one entry with a divergent name, is far more likely a typo in the
-- art than an authored intent, and the project manager ruled it so.
--
-- SO THE TWO CANDIDATE VALUES ARE 45 (what the shipped art literally says) AND 42 (what its family says),
-- and 42 was chosen on which future is cheaper to be wrong in. If the art is corrected to 24.0 - the
-- expected outcome - then 42 is already right and no migration follows. If 22.0 turns out to be intended,
-- one UPDATE sets this spell to 45. Choosing 45 would have got the second case right and required a
-- migration in the first.
--
-- THE PRICE IS STATED RATHER THAN BURIED: until the art is corrected, this one spell's flight time
-- disagrees with its own authored `speed_tiles` by 8%. That is a knowing exception to 4.33a for one row,
-- not a new rule, and correcting the art is the client's to do - not this side's.
--
-- ---------------------------------------------------------------------------------------------------
-- ENERGY STRIKE IS BOTH TRAVELLING AND SINGLE-BEAT, WHICH IS CONSISTENT AND WORTH SAYING OUT LOUD.
-- It authors 60 tiles per second, so it has a shot in flight; 0069 put it on emits_beats 2 because its
-- art is "count 8, spread.radius 1.5" - one arcane burst that scatters itself, not eight separate
-- impacts. The two facts do not conflict. Its 17 ms ramp now governs the arrival of that single beat,
-- which is exactly what a flight time is for, and the scatter happens in the art once the beat lands.
--
-- ---------------------------------------------------------------------------------------------------
-- THE TWENTY-FOUR THAT KEEP 40, because "unchanged" is a decision here and not an omission.
--
-- BLIZZARD IS EXPLICITLY NOT TOUCHED. Its 40 was chosen deliberately in 0066 to keep its widest wire span
-- (360 ms) under its art's authored 483 ms volley span, so that `spell_player::beat_delays` never
-- compresses it at any legal aim. Deriving a step from its filler speed would break a number the user
-- tuned by eye and signed off. Its storm IS many impacts sweeping the ground - the sweep-cadence job, not
-- the flight-time job.
--
-- The rest divide the same way: the linear spells (lightning_bolt, bloody_shock_wave) and the area
-- spells (tremor, the four ice spells, lightning_strike, meteor_strike, poison, mass_poison) sweep or
-- land in place rather than fly; the utility spells (heal, great_heal, the two stamina restores, cure,
-- create_food, cancellation, the four protections, defense_shield, greater_defense_shield) and
-- `lightning` have nothing in flight at all. For every one of them 40 is a cadence, and this file has
-- nothing to say about cadences.
--
-- RE-RUNNABLE, and keyed on `spells.spell_name` rather than on id - ids are auto-increment since 0060
-- and say nothing about which spell they mean. Three unconditional UPDATEs over fixed name lists reach
-- the same state from any starting value, including from a re-run of themselves.

-- ---------------------------------------------------------------------------------------------------
-- 20.0 tiles/sec -> 50 ms/tile. The fire family, which has been arriving 20% early.

UPDATE spells SET beat_step_ms = 50
WHERE spell_name IN (
	'fire_ball',
	'fire_strike',
	'mass_fire_strike');

-- ---------------------------------------------------------------------------------------------------
-- 24.0 tiles/sec -> 42 ms/tile. The bolt family, which 0066 already derived 40 from and which therefore
-- barely moves. `mass_magic_missile` takes the family value by ruling, not by derivation - see above.

UPDATE spells SET beat_step_ms = 42
WHERE spell_name IN (
	'energy_bolt',
	'magic_missile',
	'triple_energy_bolt',
	'mass_magic_missile');

-- ---------------------------------------------------------------------------------------------------
-- 60.0 tiles/sec -> 17 ms/tile. The lightning family plus Energy Strike: the largest correction in this
-- file, and the one the catalogue was most obviously wrong about.

UPDATE spells SET beat_step_ms = 17
WHERE spell_name IN (
	'energy_strike',
	'lightning_arrow',
	'mass_lightning_arrow');
