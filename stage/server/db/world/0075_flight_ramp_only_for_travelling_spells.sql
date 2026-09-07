-- release: 0.1.1-alpha
-- world.db schema v75: `spells.beat_step_ms` STOPS BEING CHARGED TO SPELLS THAT THROW NOTHING. Twenty
-- three of the thirty four seeded rows go to 0; ten keep the ramp they were given for flying; ONE -
-- Blizzard - is held at 40 as a named exception and is the whole of section 3. No column is added, no
-- column changes meaning, and no magnitude moves - 0075 writes one integer and nothing else.
--
-- WHY. User, 2026-09-07 (design/plans/spells.md 4.51), after the server measured the post-click path and
-- found no removable latency anywhere in it:
--
--     "Yes beat_step_ms 0 should make non-projectile spells land instantly. But like ice strike, it
--      spawns items above the targeted tile area, it should do that instantly, the projectiles those
--      spawn should travel as they do now"
--
-- `beat_step_ms` is the CASTER-TO-TILE ramp: a beat's arrival is `chebyshev(caster, tile) * step`
-- (world_runtime.cpp, beat_offset_of_tile ~5760). It has been applied unconditionally since 0066 because
-- the server cannot see whether anything actually crosses that distance - travel is client display data.
-- So a spell whose ice falls out of the sky over the aim was charged for a journey it never makes. THE
-- FALL ITSELF IS NOT TOUCHED: no `fall_ms` moves, no art is retimed, and the client's drop plays on top
-- exactly as it does today (4.51).
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE DISCRIMINATOR IS THE ART, AND IT WAS RE-DERIVED HERE RATHER THAN COPIED FROM THE BRIEF.
--
-- The only authority on whether something leaves the caster's hand is `spell_player::travels_from_caster`
-- (client/spell_player.cpp:1327): a spell TRAVELS if any layer of its `projectile` block spawns art and
-- does not carry `spawn_point: "target"` (the field parses at spell_player.cpp:604; the default anchor is
-- the caster). That predicate was re-run by hand over all 66 entries of the deployed data/spells.json
-- (effects.hba, deployed 2026-09-07 12:15) and it partitions them 11 / 4 / 51:
--
--   TRAVELS  11  magic_missile, energy_bolt, lightning_arrow, fire_ball, fire_strike, mass_magic_volley,
--                triple_energy_bolt, mass_fire_strike, mass_lightning_arrow, mass_magic_missile,
--                energy_strike
--   FALLS     4  blizzard, ice_strike, mass_ice_strike, meteor_strike  (spawn_point: target, fall_ms
--                269-300, spawn_height 220-460)
--   NEITHER  51  everything else - no projectile block at all
--
-- MAPPED ONTO THE THIRTY FOUR SEEDED ROWS THROUGH `spells.display_id`, ten rows travel and twenty four do
-- not. Two details in that mapping are easy to get wrong and are recorded rather than left implicit:
--
--   - the row `mass_magic_missile` displays as `mass_magic_volley`, so it takes the volley's class. The
--     art entry that is literally named `mass_magic_missile` also travels, but NO seeded row points at
--     it - it is unreferenced, which is why the art has eleven travellers and the catalogue has ten.
--   - `lightning_strike` and `lightning_bolt` DO draw a bolt from the caster's hand, but as a BEAM on
--     their impact layers (`beam.from.anchor: "caster"`), not as a projectile. A beam is instantaneous by
--     construction - it has no flight to pay for - and `travels_from_caster` does not see it. Both are
--     NEITHER and both go to 0. This is the one place where "something is drawn crossing the ground" and
--     "something travels" genuinely disagree, and the predicate is right and the eye is wrong.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. WHAT THE RAMP WAS ACTUALLY BUYING ON THE ROWS BELOW, MEASURED - because "the whole footprint now
-- lands at once" sounds like it collapses a shape, and on twenty of the twenty three it collapses nothing.
--
-- The ramp can only shape a cast if the cast emits beats on MORE THAN ONE reach. Every beat-emitting
-- outcome in the catalogue was listed and classified by its `target` and `radius`:
--
--   TWENTY OF THE TWENTY THREE emit a schedule of ONE TILE or ONE BEAT - target_entity (1), target_tile
--   (2), or an `emits_beats` mode 2 single-at-aim. Their whole wire schedule is a single offset, so the
--   ramp was pure dead delay with no relative timing to lose. There is literally nothing to collapse:
--   heal, create_food, great_heal, stamina_recovery, great_stamina_recovery, defense_shield,
--   greater_defense_shield, magic_protection, arrow_protection, lightning, tremor, meteor_strike,
--   lightning_bolt, bloody_shock_wave, chill_wind, mass_chill_wind, poison, mass_poison, cure,
--   cancellation.
--
--   THE DELAY REMOVED IS `reach * 40` ON THAT ONE BEAT: 400 ms at ten tiles, 520 ms at the seeded
--   cast_range of 13. The client agent measured `heal` arriving with `deadline_ms 400` at ten tiles on
--   2026-09-07, which is this arithmetic exactly and is the number 4.51 was written against.
--
--   THE OTHER THREE have a footprint, and each one's internal reach span is already smaller than its own
--   authored volley, so the ramp was not what gave them their rhythm:
--
--     spell             footprint (tiles from aim)   reach span   ms at 40   authored volley
--     lightning_strike  scatter 2 + radius 1 = +-3        6          240        600 ms (6 x 120)
--     mass_ice_strike   scatter 2 + radius 1 = +-3        6          240        360 ms jitter
--     ice_strike        scatter 2 + radius 0 = +-2        4          160        300 ms jitter
--
-- BLOODY SHOCK WAVE IS THE CASE WORTH NAMING, because it looks like a corridor spell and is not one on
-- the wire. Its line and area outcomes both carry `emits_beats` 0 - UNDRAWN - and only its aimed-tile
-- outcome emits, so the wire schedule is a single beat. The ripple that runs down its path is the
-- CLIENT's own `position.along_path` (count 7, start_tiles 2, jitter 20 ms), authored in the art and
-- untouched by anything here. Lightning Bolt is the same shape: line and area undrawn, one beat at the
-- aim. Both simply stop waiting up to 520 ms to start.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. BLIZZARD IS HELD AT 40. THIS IS A DELIBERATE, NAMED EXCEPTION TO 4.51 AND IT NEEDS A DECISION.
--
-- Blizzard is a FALLS spell by the predicate in section 1 (ice_shard_a/b/c, spawn_point: target,
-- spawn_height 220, fall_ms 269), so the rule as written puts it at 0. It is not zeroed here, for one
-- measured reason: IT IS THE ONLY SPELL IN THE CATALOGUE WITH A BEAT-EMITTING CORRIDOR. Its outcomes 1
-- and 2 are `line_caster_to_target` with `emits_beats` 1, and no other row in the whole spell_outcomes
-- table pairs target 5 with a beat mode above 0. Every other non-travelling spell resolves to a point;
-- Blizzard resolves to a walk.
--
-- WHAT THE RAMP IS DOING THERE IS NOT WHAT 4.51 IS ABOUT. 4.51 removes a wait for a journey nothing
-- makes. Blizzard never had that wait: `line_start_tiles` is 2 and the four-arm plus around corridor step
-- 2 puts a tile ONE square from the caster, so its NEAREST beat sits at reach 1 - 40 ms after the click,
-- already instant. 0066 measured the whole table by simulating every legal aim, and the span between a
-- cast's nearest and furthest beat is 120 ms at aim reach 1 rising to 360 ms at reach 9. So of Blizzard's
-- ramp, 40 ms is delay and the remaining 120-360 ms is SWEEP - the storm rolling out along the corridor.
-- Zeroing it would buy the user 40 ms and spend the sweep.
--
-- AND THE CLIENT CANNOT PUT THE SWEEP BACK. `spell_player::beat_delays` takes the non-travelling branch
-- for Blizzard and computes `offset * scale + rand * dither`. At `beat_step_ms` 0 every offset is 0, so
-- every tile of a corridor up to nine tiles long would land inside a single `rand(0, 21 ms)` dither - the
-- authored jitter step. The corridor would not sweep slower; it would stop sweeping, and both the picture
-- and the damage would arrive as one flat instant down the whole line.
--
-- 0070 ALREADY RULED ON THIS EXACT SPELL FOR THIS EXACT REASON and is quoted rather than paraphrased:
-- "BLIZZARD IS EXPLICITLY NOT TOUCHED ... Its storm IS many impacts sweeping the ground - the
-- sweep-cadence job, not the flight-time job." 0066 chose its 40 to keep the widest wire span (360 ms)
-- under the art's authored 483 ms volley so `beat_delays` never compresses it at any legal aim, and the
-- user picked that number by eye. Discarding a tuned number on a rule aimed at a different problem is the
-- kind of change that is noticed a week later and blamed on something else.
--
-- THE DECISION THIS DEFERS, STATED PLAINLY so it is not silently settled by omission: if the user wants
-- Blizzard simultaneous too, it is one UPDATE in a later migration and this header is the reason it was
-- not taken here. Nothing about the exception is load-bearing - it is one row holding one value.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE MULTI-STRIKE STAGGER SURVIVES A ZERO RAMP, CHECKED IN THE CODE AND NOT ASSUMED.
--
-- `world_runtime::strike_beat_offset_ms` (world_runtime.cpp:5152) is `ramped_ms + roll_index *
-- strike_step_ms`, and `ramped_ms` is `reach * beat_step_ms`. The two terms are ADDED, so a zero ramp
-- deletes the journey and leaves the volley's own rhythm entirely intact. Of the rows zeroed here only
-- `lightning_strike` authors a stagger (6 strikes, strike_step_ms 120; scatter 2, radius 1):
--
--   before   reach*40 (up to 520) + tile spread (<=240) + stagger (600)  ->  a schedule spanning <=840 ms
--   after    stagger only                                               ->  exactly 0, 120, ... , 600 ms
--
-- AND IT GETS BETTER, NOT WORSE, WHICH IS WORTH RECORDING. `beat_delays` compresses a non-travelling
-- spell whenever the wire span exceeds the authored volley span. Lightning Strike's authored span is
-- 6 x 120 = 600 ms, so at a wire span of 840 the client was scaling the whole schedule by 0.71 - the
-- volley the art authors has never actually played at its authored cadence. At a zero ramp the wire span
-- is exactly 600, the scale is 1.0, and it plays as authored for the first time.
--
-- The three-strike rows that author no stagger (triple_energy_bolt, mass_fire_strike, step 0) are both
-- TRAVELS and are not touched at all.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. THE TEN THAT KEEP THEIR RAMP, AND A CORRECTION TO THE RECORD.
--
-- energy_bolt 28, magic_missile 28, mass_magic_missile 28, fire_strike 33, triple_energy_bolt 42,
-- fire_ball 50, mass_fire_strike 50, lightning_arrow 17, mass_lightning_arrow 17, energy_strike 17.
-- Something really does cross the ground for all ten and the user has explicitly accepted that delay
-- (4.51). Four of them were sped up 50% only two migrations ago in 0073 and NOTHING here reverses that.
--
-- THE CORRECTION: it is often said that only seven spells ever carried a deliberate `beat_step_ms`. It is
-- TEN. 0070 wrote all ten of the values above (50 to three rows, 42 to four, 17 to three) and 0073 then
-- moved four of them; 0066 seeded the other twenty four with its DEFAULT of 40 and wrote no UPDATE at
-- all. The number matters because of what it means for this file: THE TWENTY FOUR ROWS 0075 REACHES ARE
-- EXACTLY THE TWENTY FOUR 0070 DELIBERATELY LEFT AT 40 under the heading "THE TWENTY-FOUR THAT KEEP 40",
-- and they are the same twenty four for the same reason - 0070 had already partitioned the catalogue by
-- whether anything flies, and simply had nothing to say about the ones that do not. No deliberate value
-- is overwritten by this migration. Every row it touches is still sitting on 0066's default.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. WHAT DOES NOT MOVE. No magnitude, no chance, no radius, no strike count, no scatter, no expected-hits
-- figure: this is a timing change and only a timing change. `beat_step_ms` is read in exactly one place,
-- `spell_service.cpp` ~470, and appears nowhere under src/client or src/shared - it never reaches the
-- wire or the content cache as a value, only as the offsets it produces, so no cache version moves and
-- the client needs no change to accept this.
--
-- THE ONE CONSEQUENCE THAT IS INTENDED AND SHOULD NOT SURPRISE ANYONE (4.4a, 4.44): `beat_step_ms` drives
-- the DAMAGE deadline and the drawn beat with one expression, by design. At 0, damage on these rows lands
-- at the resolve while the shards are still visibly falling. That is correct - `offset_ms` is an ARRIVAL
-- time, the client launches early and stretches the flight to meet it, and at 0 there is nothing to
-- stretch, so it draws the fall from the moment it hears. For Lightning Bolt and Bloody Shock Wave it
-- also means their UNDRAWN corridor damage, which previously trickled outward over as much as 360 ms
-- with nothing on screen to explain it, now applies with the beat the player can actually see.
--
-- RE-RUNNABLE, and keyed on `spells.spell_name` rather than on id - ids are auto-increment since 0060 and
-- say nothing about which spell they mean. Two unconditional UPDATEs over fixed name lists reach the same
-- state from any starting value, including from a re-run of themselves.

-- ---------------------------------------------------------------------------------------------------
-- THE THREE FALLERS. Ice and stone that spawn over the destination and drop onto it. Ice Strike is the
-- spell the user named, and Meteor Strike is the extreme case: a single beat at the aim that was waiting
-- up to 520 ms before a rock that starts 460 px above the ground was allowed to begin falling.
-- Blizzard is the fourth faller and is deliberately absent - section 3.

UPDATE spells SET beat_step_ms = 0
WHERE spell_name IN (
	'ice_strike',
	'mass_ice_strike',
	'meteor_strike');

-- ---------------------------------------------------------------------------------------------------
-- THE TWENTY THAT THROW NOTHING AT ALL. Heals, buffs, cures and curses that resolve on a body; the two
-- beam spells whose bolt is instantaneous by construction; the two corridor spells whose sweep is client
-- art over a single wire beat; and the ground effects that appear where they are aimed. For every one of
-- them the ramp was the entire wait between the click and the spell, and it bought nothing.

UPDATE spells SET beat_step_ms = 0
WHERE spell_name IN (
	'heal',
	'great_heal',
	'cure',
	'cancellation',
	'create_food',
	'stamina_recovery',
	'great_stamina_recovery',
	'defense_shield',
	'greater_defense_shield',
	'magic_protection',
	'arrow_protection',
	'poison',
	'mass_poison',
	'lightning',
	'lightning_strike',
	'lightning_bolt',
	'bloody_shock_wave',
	'tremor',
	'chill_wind',
	'mass_chill_wind');
