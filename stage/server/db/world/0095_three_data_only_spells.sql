-- release: 0.1.1-alpha
-- world.db schema v95: THREE OF THE FOUR "DATA ONLY" SPELLS OF DECISION 4.50 - Earth Shock Wave,
-- Earthworm Strike and Absolute Magic Protection. Content only: no column is added, dropped or
-- renamed, no constraint changes, and no existing spell's numbers move. Every mechanism these three
-- need already shipped, which is exactly why 4.50 groups them as "ready".
--
-- THE FOURTH ONE - CELEBRATING LIGHT - IS DELIBERATELY NOT HERE. It cannot be expressed by this
-- schema today and the reason is measured rather than assumed; section 7 carries the finding and the
-- rows to seed once the server can hold them, so nothing is lost by leaving it out.
--
-- WHY. User, 2026-09-07, answering every unbuilt spell in one pass (design/plans/spells.md 4.50; the
-- item numbers below are the user's own and are not renumbered):
--
--   item 1  Earth Shock Wave           "similar to blizzard, except it comes from the ground animation
--                                       wise and deals damage and splash damage along the way."
--   item 2  Earthworm Strike           "Single target damage with splash damage"
--   item 3  Absolute Magic Protection  "what it says. Complete magic protection except for
--                                       cancellation, which removes any protective magic."
--
-- ---------------------------------------------------------------------------------------------------
-- 1. EARTH SHOCK WAVE IS BLIZZARD'S GEOMETRY, COPIED ROW FOR ROW, NOT A HAND-ROLLED LOOKALIKE.
--
-- Magic.cfg #96 and #91 carry IDENTICAL effect triples - `5 1 20` and `7 8 16` - so the original built
-- Earth Shock Wave out of Blizzard's numbers with earth attributes. The user's sentence says the same
-- thing in words: the same corridor, rising instead of falling. Every geometry column below is the
-- LIVE Blizzard row read at schema 94, not 0055's original seed, because "Blizzard's geometry" means
-- the geometry Blizzard has after 0071/0074/0076 rather than the one it shipped with:
--
--                        blizzard (live v94)    earth_shock_wave
--   cast_range_tiles           9                      9      the 1999 walk i = 2..9 (0055)
--   area_x_tiles / y           1 / 1                  1 / 1  half-extents: the 3x3 at the aim
--   line_start_tiles           2                      2
--   line_length_tiles         13                     13
--   line_width_tiles           1                      1      the 1999 four-arm plus at every step
--   max_hits_per_target_total  3                      3      the uniform cap (0090)
--   beat_step_ms              40                     40      section 5
--   behaviour                  1 ice_linear           1 ice_linear
--   area_shape                 4 line_plus            4 line_plus
--   target_kind                2 ground               2 ground
--   element                    4 water                1 EARTH   <- the only geometry-adjacent change
--
-- THE OUTCOME SET IS BLIZZARD'S MINUS ITS RIDER. Blizzard carries four rows; Earth Shock Wave carries
-- three, and the missing one is the chill (kind 6, status 1, 2000 ms). That is not an oversight: the
-- user's sentence for this spell is "deals damage and splash damage along the way" and names no
-- status, water freezes where earth does not, and there is no earth status in the catalogue to apply.
-- The three that remain are copied exactly, INCLUDING the two details a hand-rolled version would get
-- wrong:
--
--   ORDINAL 1  the corridor, `line_caster_to_target`, RADIUS 1. The radius is the per-step splash
--              square 0076 seeded on Blizzard for this exact sentence ("Which blizzard should also be
--              doing"). It unions with the 1999 five-tile plus rather than adding to it, so a step is
--              nine tiles each pushed once (0076 section 6). VERIFIED BEFORE COPYING: Blizzard's
--              ordinal 1 carries `radius = 1` on the live row, so 4.50 item 1's "AND IT CHANGES
--              BLIZZARD" clause is already satisfied by 0076 and THIS FILE CHANGES NO BLIZZARD ROW.
--   ORDINAL 3  the 3x3 at the aim, `splash_damage_pct` 100. Every tile of the area pays FULL damage,
--              which is why the aim tile takes the area at 1.0 and the corridor at 0.5.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. EARTHWORM STRIKE IS ENERGY BOLT'S SHAPE AT ITS OWN NUMBERS.
--
-- "Single target damage with splash damage" is one outcome row: `area_around_target` at radius 1, with
-- `splash_damage_pct` 50 so the eight tiles around the victim take half. That is Energy Bolt exactly,
-- and Energy Bolt is the only spell in the catalogue whose description already says this sentence
-- ("the discharge catches everything a pace around them for half as much").
--
--                        energy_bolt (live v94)  earthworm_strike
--   behaviour                  2 direct               2 direct
--   target_kind                1 entity               1 entity
--   area_shape                 1 rect                 1 rect
--   element                    2 air                  1 EARTH
--   cast_range_tiles          13                     13
--   area_x_tiles / y           1 / 1                  1 / 1
--   max_hits_per_target_total  3                      3
--   beat_step_ms              28                     28     section 5 - FLAGGED, not settled
--   outcome                    kind 1, target 3, radius 1, splash 50, emits_beats 2, experience 1
--
-- ONE DAMAGE ROW MEANS ONE APPLICATION on a centred victim, so the cap of 3 never binds and the band
-- is the whole of the spell. That is the opposite of Earth Shock Wave, where the band is a third of
-- it, and it is why the two bands below look nothing like each other at similar strength (section 4).
--
-- ---------------------------------------------------------------------------------------------------
-- 3. ABSOLUTE MAGIC PROTECTION IS TOTAL IMMUNITY, AND THE POLARITY WAS CHECKED AGAINST THE LIVE ROWS.
--
-- THE COLUMN 4.50 ITEM 3 NAMES DOES NOT EXIST ANY MORE, and seeding what it says would have produced
-- the exact opposite of what it means. 4.50 was written against `status_effects.magic_damage_pct`
-- (percent of magic damage TAKEN, so 0 was immunity) and says "magic_damage_pct 0". That column was
-- retired by 0078: it survives on the table but every row was set to 100 and no code reads it. What
-- replaced it is a CHILD TABLE, `status_effect_damage_modifiers`, keyed on a damage aspect, whose
-- `protection_pct` runs the other way:
--
--     0 = protects against nothing (the default)   50 = half   100 = TOTAL IMMUNITY
--
-- Read off the live rows before authoring, not taken on report:
--
--     status 4  magic_protection   damage_type 6 (magic)  protection_pct 50
--     status 5  arrow_protection   damage_type 12 (arrow) protection_pct 50
--
-- SO THE SEED IS 100 AND NOT 0. A 0 would have made "Complete magic protection" mean "no protection
-- at all" - a silent, total inversion of the user's sentence, on a row nothing would have flagged.
--
-- THE WHOLE PATH WAS WALKED TO CONFIRM 100 REALLY MEANS IMMUNE, because a protection that leaks 1
-- point is not what "complete" means:
--
--   world_runtime.cpp:4409  scale *= (100 - protection) / 100  ->  0.0 at 100, composed by multiplied
--                           remainders across every matching status
--   world_runtime.cpp:8289  the magic mitigation step is "rounded to nearest with NO FLOOR", and the
--                           comment states why in terms of this exact case: "A floor of 1 here would
--                           let damage through a magic_protection_pct of 100, and TOTAL IMMUNITY IS
--                           THE ONE THING THAT VALUE EXISTS TO EXPRESS."
--   cache_service.cpp:409   the client's `{magic_protection_pct}` token is built from this same child
--                           row, so the description below resolves to "100%" and cannot drift from
--                           the number the resolver uses.
--
-- IT JOINS EXCLUSIVE GROUP 1, the one the other four wards already share, so a character may hold
-- exactly one ward at a time and `live_exclusive_rival` refuses the second (world_runtime.cpp:9608).
-- Its `reapply_policy` is 1 (refresh), matching all four.
--
-- CANCELLATION GAINS A FIFTH `remove_status` ROW. It is still four explicit rows keyed on status id -
-- the "deliberate vs effect" CLASS column that was proposed for it has not been built - so a new ward
-- is not stripped until a row names it, and a ward Cancellation cannot touch is not what item 3 asks
-- for. THE CAP DOES NOT BITE: 0091 section 10 records that non-damage outcomes stopped spending the
-- hit budget, which is why 0091 could take Cancellation from 4 back to the uniform 3 while all four
-- removals still fire. A fifth is safe for the same reason.
--
-- `display_id` IS `spin_slash`, WHICH IS MAGIC PROTECTION'S OWN AURA, and that is a knowing
-- compromise rather than a copy-paste. 4.53 requires every status to author a body visual, and the
-- five ids in use (`fire_ring`, `fire_ring_blue`, `spin_slash`, `summon_swirl`,
-- `poison_cloud_small`) are the only ones this file can VERIFY exist - data/spells.json and
-- data/effects.json live inside a compressed .hba the schema cannot read, and an unknown id draws
-- nothing at all with only a client-side warning. Sharing an aura costs less than it looks: the two
-- wards are mutually exclusive, so no observer can ever see both at once and the only ambiguity is
-- which of the two a glow is. A distinct aura is a client authoring task and a one-line UPDATE.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE TWO DAMAGE BANDS, FROM 0092'S CURVE, WITH 0092'S OWN PER-OUTCOME CORRECTION.
--
--     target_damage(spell) = 1.333375 * (required_int * mana_cost) ^ 0.481382
--
--   earth_shock_wave   200 * 180 = 36000  ->  208.10
--   earthworm_strike    97 *  80 =  7760  ->   99.42
--
-- THE CORRECTION 0092 APPLIED IS THE WHOLE POINT AND IS RE-APPLIED HERE: the curve fits the TOTAL a
-- target takes, not what one outcome deals, so a band is that total divided by the spell's own
-- multiplicity. 0092 did it as `multiplier = target / MEASURED`, scaling both endpoints of a known
-- band; a brand-new spell has no measured value of its own, so the measurement of the spell whose
-- shape it copies is used and the multiplier is taken against THAT:
--
--   spell              copies        reference band  reference lands  multiplier  band     lands
--   earth_shock_wave   blizzard      37-59           200.26           1.0391      38-62    208.56
--   earthworm_strike   energy_bolt    8-20            23.31           4.2654      34-86    100.00
--
-- Rounded OUTWARD (min down, max up), the rule 0090, 0091 and 0092 all used. Error against target:
-- +0.22% and +0.59%, both inside the band 0092 measured for itself (19 of its 21 within 1.3%).
--
-- THE REFERENCE FIGURES ARE RE-SIMULATED HERE AND NOT COPIED, so the multipliers rest on this file's
-- own arithmetic rather than on a table in another one. The simulation walks every value of the
-- uniform roll through `roll_outcome_magnitude`'s `lround(roll * (1 + MAG * 0.33333 / 100))` and then
-- `splash_scaled_magnitude`'s rounding and non-zero floor, per application. It reproduces 0092's own
-- measured column to within a rounding step - blizzard 200.26 against its 200.2, energy_bolt 23.31
-- against its 23.3 - which is the check that says the model is the resolver's and not a fresh guess.
--
-- MULTIPLYING AGAINST THE REFERENCE'S MEASURED VALUE AND NOT ITS TARGET IS DELIBERATE. Energy Bolt
-- lands 2.7% above its own curve target because outward rounding on a 12-point band is coarse; taking
-- its target as the divisor instead would have inherited that error and compounded it into a 35-88
-- band at +3.1%. This is exactly 0092's `multiplier = target / measured_now`, with the reference
-- spell's measurement standing in for a measurement a spell that does not exist yet cannot have.
--
-- HOW THE MULTIPLICITY IS COUNTED, since it is what makes the two bands incomparable:
--
--   at 200 MAG a roll is multiplied by 1 + 200 * 0.33333 / 100 = 1.66666 (roll_outcome_magnitude)
--
--   earth_shock_wave   mean roll 50   x 1.66666 = 83.3 per roll, and the aim tile takes THREE of
--                      them: 0.5 + 1.0 + 1.0 = 2.5  ->  208.6. WHICH OF THE THREE IS SPLASHED IS THE
--                      DETAIL THAT DECIDES THE BAND, and it is not the one the splash column suggests:
--                      the CORRIDOR is the splashed roll, because `collect_line_tiles` breaks within
--                      Chebyshev 1 of the aim so the aim tile is never a walked step and never direct
--                      (0092 section 8). The area's centre and the aimed tile are both IMPACT tiles
--                      and pay in full, and ordinal 3's `splash_damage_pct 50` is therefore never read
--                      by a centred victim - it prices the eight tiles around them. Getting this
--                      backwards costs 20% of the spell, so it was simulated rather than reasoned.
--                      0076 measured the aim tile at "exactly 3 rolls at EVERY legal aim" once the
--                      corridor carries radius 1, so the cap of 3 binds exactly and clips nothing.
--   earthworm_strike   mean roll 60   x 1.66666 = 100.0, taken ONCE - the victim stands on the impact
--                      tile of an `area_around_target`, so they are direct and the 50% prices the
--                      ring around them  ->  100.0
--
-- WHERE THEY SIT AGAINST THEIR NEIGHBOURS (per-target at 200 MAG, from 0092 section 4):
--
--   c6  energy_strike 75.6 | mass_fire_strike 86.7 | mass_chill_wind 94.2 | EARTHWORM STRIKE 100.0
--   c7  lightning_strike 117.3 | bloody_shock_wave 125.2 | mass_ice_strike 132.9
--   c8  meteor_strike 154.1 | mass_magic_missile 179.8
--   c9  blizzard 200.2 | EARTH SHOCK WAVE 208.3
--
-- Earthworm Strike is the top of circle 6 and sits below circle 7's floor; Earth Shock Wave becomes
-- the strongest spell in the game, which is what an INT 200 / 180 mana spell should be and what the
-- user asked for when they last ranked the top of the ladder.
--
-- 0092'S MONOTONICITY GUARANTEE SURVIVES, and it had to be checked rather than assumed - 0092 section
-- 2 states plainly that its zero circle-order violations depend on `required_int * mana_cost` being
-- monotone in circle, which is a property of the CONTENT, and this file is content. The products
-- across every damage spell in the catalogue, with these two inserted:
--
--   c0    96 | c1   360 | c2   702 | c3  1122 1216 1224 | c4  1800 2024 2304
--   c5  2900 3300 3540 | c6  4355 6000 6930 [7760] | c7  11070 12600 14160
--   c8 19200 26560 | c9 33150 [36000]
--
-- STILL STRICTLY INCREASING WITH NO CROSSING. Neither product straddles a circle boundary, so no
-- existing band needs re-deriving and 0092's zero stands. (The six field spells of 0094 are not on the
-- curve and are excluded from this table for the same reason 0094 excluded them.)
--
-- ---------------------------------------------------------------------------------------------------
-- 5. THE TWO TIMING VALUES, AND THE ONE OF THEM THAT IS FLAGGED RATHER THAN SETTLED.
--
-- 4.51 rules that `beat_step_ms` - the caster-to-tile ramp - is 0 for any spell whose projectiles do
-- not travel from the caster, and that THE DISCRIMINATOR IS THE ART: the client's
-- `travels_from_caster` / `spawn_point` is the only place that knows, and the server's number is
-- derived from it.
--
--   EARTH SHOCK WAVE keeps Blizzard's 40 and that is not a guess. A corridor spell's ramp IS the wave
--   sweeping outward along the ground: `chebyshev(caster, tile) * beat_step_ms` is what makes step 2
--   land before step 9, and the user's own sentence for this spell is "deals damage and splash damage
--   ALONG THE WAY". A 0 would resolve the whole corridor at once and the sweep would stop existing.
--
--   EARTHWORM STRIKE takes Energy Bolt's 28 BECAUSE IT COPIES ENERGY BOLT, and this is the one value
--   in the file that may want a one-line correction later. Energy Bolt genuinely flies - it is one of
--   the four spells 0076/0083 sped up from 42 to 28 precisely because something crosses the ground -
--   whereas a worm erupting from beneath the victim plausibly does not. THE SCHEMA CANNOT SETTLE THIS:
--   the answer is in data/spells.json inside a compressed .hba. If `earthworm_strike` does not author
--   `travels_from_caster`, 4.51 says this should be 0 and the fix is one UPDATE. Named here so it is
--   a known open value rather than a number nobody ever questioned.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. WHICH PAGE OF THE BOOK EACH ONE LANDS ON, AND THE ROW COUNT THAT GATES IT.
--
-- The spell book page holds EIGHT rows. Circles are the user's own grouping (0086 section 3), not a
-- re-derived banding, so each of these is placed by where its INT sits among the spells already on
-- that page:
--
--   spell                       INT    circle  page was  page becomes
--   earthworm_strike             97      6         3          4        c6 held 67-77 and c7 holds
--                                                                     105-135, so 97 falls in the gap
--                                                                     between them and either page
--                                                                     would keep the ladder ordered.
--                                                                     c6 takes it because c6 was the
--                                                                     thinnest page in the book at 3,
--                                                                     and because the spell's landed
--                                                                     100.0 sits nearer c6's top
--                                                                     (94.2) than c7's floor (117.3).
--   absolute_magic_protection   112      7         5          6        squarely inside c7's 105-135
--   earth_shock_wave            200      9         1          2        above Blizzard's 195, and the
--                                                                     only spell in the game above it
--
-- NO CIRCLE EXCEEDS EIGHT, and this was projected over the WHOLE catalogue before the three above were
-- placed rather than checked after. 4.50 lists 31 unbuilt spells; 0094 shipped six of them and the
-- user skipped Haste, so 24 remain, of which this file lands three. Placing the other 21 by INT
-- against the pages they fall on gives the finished book:
--
--   c0 3 | c1 6 | c2 8 | c3 8 | c4 7 | c5 8 | c6 8 | c7 7 | c8 6 | c9 3   = 64 spells, none over 8
--
-- FOUR PAGES REACH EXACTLY EIGHT - c2, c3, c5 and c6 - so they have no slack left and any later spell
-- that wants one of them displaces something. C6 IS THE ONE THIS FILE FILLS: Earthworm Strike takes it
-- to 4, and Scan (70), Confusion (75), Armor Break (97) and Resurrection (100) take it to 8. Armor
-- Break and Resurrection are the two that could go to c7 instead - c7 finishes at 7 and has the room -
-- so nothing here forces their placement, but the choice stops being free once they are seeded.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. CELEBRATING LIGHT IS NOT SEEDED, AND THIS IS THE MEASUREMENT THAT SAYS WHY.
--
-- 4.50 item 4: "just that, a firework spell. It must match the original, no damage just visual and
-- sound", and it asks that the resolver be confirmed to tolerate an empty outcome set. It was
-- confirmed, and the answer is that IT TOLERATES ONE PERFECTLY AND THE SPELL STILL DOES NOTHING - the
-- failure is one step further on than the question expected, and it is silent:
--
--   1. `spells.outcome_set_id` NULL is accepted without a warning. spell_service.cpp:861 only warns
--      when a set is NAMED and has no surviving rows, so a spell with no set at all loads clean.
--   2. The resolver runs to completion over zero outcomes and still broadcasts `spell_cast_resolved`
--      (world_runtime.cpp:7602) - so the cast is not refused and the wind-up ends correctly.
--   3. BUT THE BROADCAST CARRIES ZERO BEATS, AND THE CLIENT DRAWS AND SOUNDS PER BEAT. Its whole
--      visual, and its `sounded` flag, live inside `for (const spell_beat& beat : resolved.beats)`
--      (in_game_screen.cpp:4216). No beats means no sprite and no sound: exactly the two things this
--      spell exists to produce.
--
-- AND THE OBVIOUS WORKAROUND IS THE THING THE VALIDATOR REFUSES. Beats are emitted per OUTCOME, so a
-- cosmetic spell needs an outcome that collects tiles and draws without applying anything. That is
-- what `outcome_kind::none` (0) is for, and `outcome_fault` drops it with "kind 'none' does nothing"
-- (spell_service.cpp:54) - the row would be logged and discarded at boot. Every other kind that
-- survives the validator DOES something: damage and heal need a magnitude above 0, apply_status needs
-- a status and a duration, restore/drain need a pool. `teleport` and `resurrect` pass the validator
-- and are refused by the resolver, so they would technically draw and harm nobody - and they are NOT
-- used here, because Recall is item 6 of the same decision and the day `teleport` is implemented this
-- firework would start moving people.
--
-- SO THE ENGINE CANNOT EXPRESS A PURELY COSMETIC SPELL, and shipping a row anyway would put a spell
-- in the book that costs 20 mana, ends its own wind-up and produces silence. The change it needs is
-- small and it is the SERVER's, not this schema's: let `outcome_kind::none` survive `outcome_fault`
-- when it draws (`beat_mode != beat_mode_none`), and let the apply path skip it - the enum member
-- already exists and is documented as "0 none".
--
-- THE ROWS TO SEED THE DAY THAT LANDS, written down here because a live row is not a record and this
-- header is the durable home for a pending value (team_workflow.md, migration authoring):
--
--   spell_outcome_sets  (50, 'celebrating_light')
--   spells   celebrating_light / display_id 'celebrating_light' / set 50 / behaviour 2 direct /
--            target_kind 2 ground / area_shape 0 point / element 0 none / category 0 SUPPORT /
--            required_int 25 / mana_cost 20 / circle 1 / learnable 1 / buyable 1 / learn_cost 400 /
--            cast_ms 1280 / cast_range_tiles 13 / area 0/0 / caps 0 / beat_step_ms 0 (nothing flies -
--            the firework opens where it is aimed) / castable_in_no_damage_zone 1 (it can harm nobody)
--   spell_outcomes  (id, 50, 1, kind 0 none, target 2 target_tile, radius 0, chance 100, no
--                    magnitude, no scale, emits_beats 2 single_at_aim, grants_experience 0)
--
-- Magic.cfg #14: type 5, mana 20, ReqInt 25, cost 400, Category 0, Attr 0. Category 0 is `support`,
-- and it is the correct read of a spell that does nothing to anybody - `offensive` would put it under
-- the no-magic-zone refusal for no reason. Circle 1 places it between Energy Bolt (24) and Defense
-- Shield (26), taking that page from 3 rows to 4.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. WHAT THIS FILE DOES NOT TOUCH.
--
-- No ALTER TABLE of any kind. No existing row in `spells`, `spell_outcomes`, `status_effects` or
-- `status_effect_damage_modifiers` is updated - the only write to an existing set is one INSERT of a
-- new `spell_outcomes` row into Cancellation's set 34, which adds a row and changes none. Blizzard is
-- read repeatedly and written nowhere: 4.50 item 1's change to it landed in 0076 and was verified on
-- the live row before this file was written. No band, cap, radius, mana cost or INT requirement of any
-- existing spell moves.

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOME SETS. Named after their spell, the convention since 0055; 46 is the highest in use.

INSERT INTO spell_outcome_sets (id, internal_name) VALUES
	(47, 'earth_shock_wave'),
	(48, 'earthworm_strike'),
	(49, 'absolute_magic_protection')
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name;

-- ---------------------------------------------------------------------------------------------------
-- THE STATUS. id 8; 7 (burn) is the highest in use.
--
-- Every gate is 0 and every legacy column is left at its default: `magic_damage_pct` is the column
-- 0078 retired and set to 100 on every row (100 = "takes all of it" = inert), and `speed_scale_pct` is
-- the other retirement of the same file. The protection itself is one row in the child table below;
-- NOTHING about this status lives in `status_effects` except its identity, its aura and its group.

INSERT INTO status_effects (id, internal_name, positive, exclusive_group, reapply_policy, max_stacks,
                            default_tick_ms, blocks_move, blocks_attack, blocks_cast, blocks_pickup,
                            damage_floor_hp, defense_bonus, display_id, speed_modifier_factor)
VALUES
	-- exclusive_group 1 is the one ward group (4.46): defense_shield, greater_defense_shield,
	-- magic_protection and arrow_protection already share it, so holding this refuses those and
	-- holding any of those refuses this. reapply_policy 1 (refresh) matches all four.
	(8, 'absolute_magic_protection', 1, 1, 1, 1,
	 0, 0, 0, 0, 0,
	 0, 0, 'spin_slash', 1.0)
ON CONFLICT(id) DO UPDATE SET
	internal_name = excluded.internal_name,
	positive = excluded.positive,
	exclusive_group = excluded.exclusive_group,
	reapply_policy = excluded.reapply_policy,
	max_stacks = excluded.max_stacks,
	default_tick_ms = excluded.default_tick_ms,
	blocks_move = excluded.blocks_move,
	blocks_attack = excluded.blocks_attack,
	blocks_cast = excluded.blocks_cast,
	blocks_pickup = excluded.blocks_pickup,
	damage_floor_hp = excluded.damage_floor_hp,
	defense_bonus = excluded.defense_bonus,
	display_id = excluded.display_id,
	speed_modifier_factor = excluded.speed_modifier_factor;

-- THE IMMUNITY ITSELF. damage_type 6 is `magic` (shared/game/damage.h) and is the only aspect any
-- spell in the game produces today, so 100 here is immunity to every damaging spell there is. The
-- table is SPARSE by design - no row for an aspect means no protection against it - so this ward is
-- deliberately silent about `physical` and `arrow`: it is a magic ward and nothing else.
-- `damage_modifier_factor` is the OUTGOING half and stays 1.0; a ward does not change what its bearer
-- deals.
INSERT INTO status_effect_damage_modifiers (status_effect_id, damage_type, protection_pct,
                                            damage_modifier_factor)
VALUES
	(8, 6, 100, 1.0)
ON CONFLICT(status_effect_id, damage_type) DO UPDATE SET
	protection_pct = excluded.protection_pct,
	damage_modifier_factor = excluded.damage_modifier_factor;

-- ---------------------------------------------------------------------------------------------------
-- THE SPELLS. `id` is omitted (0060 put the catalog on auto-increment) and `duration_ms` is omitted
-- (0093 retired its meaning).

INSERT INTO spells (spell_name, display_id, outcome_set_id,
                    behaviour, target_kind, area_shape, element, category,
                    required_int, required_level, mana_cost, circle, learnable, buyable, learn_cost,
                    cast_ms, cooldown_ms,
                    cast_range_tiles, area_x_tiles, area_y_tiles,
                    line_start_tiles, line_length_tiles, line_width_tiles,
                    tick_count, tick_interval_ms, hits_per_tick,
                    max_hits_per_target_per_tick, max_hits_per_target_total,
                    max_hits_per_target_per_strike, retarget_each_tick,
                    can_target_self, can_target_friendly, can_target_enemy, requires_wand,
                    beat_step_ms, castable_in_no_damage_zone)
VALUES
	-- EARTH SHOCK WAVE. Magic.cfg #96: mana 180, ReqInt 200, cost -1 so buyable 0, earth (Attr 1).
	-- Section 1: every geometry column is Blizzard's live value.
	('earth_shock_wave', 'earth_shock_wave', 47,
	 1, 2, 4, 1, 1,          -- ice_linear (the corridor walk), GROUND, line_plus, earth, offensive
	 200, 0, 180, 9, 1, 0, 0,
	 1280, 0,
	 9, 1, 1,
	 2, 13, 1,
	 1, 0, 1,                -- ONE instant resolution, the 1999 behaviour
	 0, 3, 0, 1,             -- the uniform 3-hit cap (0090); the aim tile takes exactly 3
	 1, 1, 1, 1,             -- every relationship reachable (0082); safe attack mode gates it
	 40, 0),                 -- beat_step_ms 40: the wave really does sweep outward (section 5)

	-- EARTHWORM STRIKE. Magic.cfg #64: mana 80, ReqInt 97, cost 12000, earth (Attr 1). Section 2:
	-- Energy Bolt's shape.
	('earthworm_strike', 'earthworm_strike', 48,
	 2, 1, 1, 1, 1,          -- direct, ENTITY, rect preview, earth, offensive
	 97, 0, 80, 6, 1, 1, 12000,
	 1280, 0,
	 13, 1, 1,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 28, 0),                 -- beat_step_ms 28: Energy Bolt's, and the one flagged value (section 5)

	-- ABSOLUTE MAGIC PROTECTION. Magic.cfg #65: mana 90, ReqInt 112, cost 13500, Last 60 (the 60 s the
	-- user restated), Category 2 defensive, no Attr. TILE-AIMED like the other four wards (0064), and
	-- castable inside a no-damage zone (0081) because it can harm nobody.
	('absolute_magic_protection', 'absolute_magic_protection', 49,
	 2, 2, 0, 0, 2,          -- direct, GROUND, point, no element, DEFENSIVE
	 112, 0, 90, 7, 1, 1, 13500,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1)                   -- beat_step_ms 0: nothing flies from the caster (4.51)
ON CONFLICT(spell_name) DO UPDATE SET
	display_id = excluded.display_id,
	outcome_set_id = excluded.outcome_set_id,
	behaviour = excluded.behaviour,
	target_kind = excluded.target_kind,
	area_shape = excluded.area_shape,
	element = excluded.element,
	category = excluded.category,
	required_int = excluded.required_int,
	required_level = excluded.required_level,
	mana_cost = excluded.mana_cost,
	circle = excluded.circle,
	learnable = excluded.learnable,
	buyable = excluded.buyable,
	learn_cost = excluded.learn_cost,
	cast_ms = excluded.cast_ms,
	cooldown_ms = excluded.cooldown_ms,
	cast_range_tiles = excluded.cast_range_tiles,
	area_x_tiles = excluded.area_x_tiles,
	area_y_tiles = excluded.area_y_tiles,
	line_start_tiles = excluded.line_start_tiles,
	line_length_tiles = excluded.line_length_tiles,
	line_width_tiles = excluded.line_width_tiles,
	tick_count = excluded.tick_count,
	tick_interval_ms = excluded.tick_interval_ms,
	hits_per_tick = excluded.hits_per_tick,
	max_hits_per_target_per_tick = excluded.max_hits_per_target_per_tick,
	max_hits_per_target_total = excluded.max_hits_per_target_total,
	max_hits_per_target_per_strike = excluded.max_hits_per_target_per_strike,
	retarget_each_tick = excluded.retarget_each_tick,
	can_target_self = excluded.can_target_self,
	can_target_friendly = excluded.can_target_friendly,
	can_target_enemy = excluded.can_target_enemy,
	requires_wand = excluded.requires_wand,
	beat_step_ms = excluded.beat_step_ms,
	castable_in_no_damage_zone = excluded.castable_in_no_damage_zone;

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOMES. Ids 189-193; 188 is the highest in use.
--
-- THE ORDINAL IS LOAD-BEARING on Earth Shock Wave and it is Blizzard's rule exactly: the corridor
-- resolves before the area and the area before the aimed tile, so the three rolls a centred target
-- takes arrive in the order the picture arrives in. `scale_stat` 5 (magic) at 0.33333 is the uniform
-- rate 0087 set across the whole catalogue, and `magnitude_bonus` is 0 on every row, also 0087's rule.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, status_effect_id,
                            grants_experience, emits_beats, splash_damage_pct)
VALUES
	-- --- EARTH SHOCK WAVE: Blizzard's three damage rows, without its chill rider (section 1) ---

	-- 1. THE CORRIDOR. `line_caster_to_target` walks i = 2..13 from the caster and breaks within
	--    Chebyshev 1 of the aim, painting the 1999 four-arm plus at each step; radius 1 unions a 3x3
	--    over that, so a step is nine tiles (0076). Only the spine is direct, so a target on the aim
	--    tile takes this at splash_damage_pct 50.
	(189, 47, 1, 1, 5, 1, 100,   38, 62, 0,  5, 0, 0.33333,  0, 0, NULL,  0, 1, 50),

	-- 2. THE 3x3 AT THE AIM. splash_damage_pct 100: every tile of the area pays in full, which is what
	--    makes the aim tile's total 0.5 + 1.0 + 1.0 rather than 0.5 + 0.5 + 1.0.
	(190, 47, 2, 1, 3, 1, 100,   38, 62, 0,  5, 0, 0.33333,  0, 0, NULL,  0, 1, 100),

	-- 3. THE AIMED TILE ITSELF, direct and the only roll that pays experience - 1999 granted it for the
	--    aimed roll and never for splash.
	(191, 47, 3, 1, 2, 0, 100,   38, 62, 0,  5, 0, 0.33333,  0, 0, NULL,  1, 1, 50),

	-- --- EARTHWORM STRIKE: Energy Bolt's single row (section 2) ---

	-- `area_around_target` at radius 1 is "the victim, and everything a pace around them at half".
	-- emits_beats 2 is single_at_aim: the authored art is the whole picture and the server must not
	-- multiply it into nine sprites (0069).
	(192, 48, 1, 1, 3, 1, 100,   34, 86, 0,  5, 0, 0.33333,  0, 0, NULL,  1, 2, 50),

	-- --- ABSOLUTE MAGIC PROTECTION: the ward, tile-aimed like the other four (0064) ---

	-- 60000 ms is Magic.cfg #65's Last = 60, restated by the user. The duration lives on the OUTCOME,
	-- never on `spells.duration_ms`.
	(193, 49, 1, 6, 2, 0, 100,   0, 0, 0,  0, 0, 0.0,  60000, 0, 8,  0, 1, 50),

	-- --- CANCELLATION GAINS ITS FIFTH REMOVAL (section 3) ---

	-- Ordinal 5, following the four it already carries (statuses 2, 3, 4, 5). `remove_status` spends no
	-- hit budget since the fix 0091 section 10 records, so the uniform cap of 3 does not clip it.
	(194, 34, 5, 7, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  0, 0, 8,  0, 1, 50)
ON CONFLICT(id) DO UPDATE SET
	set_id = excluded.set_id,
	ordinal = excluded.ordinal,
	kind = excluded.kind,
	target = excluded.target,
	radius = excluded.radius,
	chance_pct = excluded.chance_pct,
	magnitude_min = excluded.magnitude_min,
	magnitude_max = excluded.magnitude_max,
	magnitude_bonus = excluded.magnitude_bonus,
	scale_stat = excluded.scale_stat,
	scale_floor = excluded.scale_floor,
	scale_percent_per = excluded.scale_percent_per,
	duration_ms = excluded.duration_ms,
	tick_ms = excluded.tick_ms,
	status_effect_id = excluded.status_effect_id,
	grants_experience = excluded.grants_experience,
	emits_beats = excluded.emits_beats,
	splash_damage_pct = excluded.splash_damage_pct;

-- ---------------------------------------------------------------------------------------------------
-- THE LOCALIZATION. Namespace `spell` for the book, `status_effect` for the icon tooltip; both are
-- delivered by the content cache and never resolved onto the wire.
--
-- EVERY NUMBER IN THESE SENTENCES IS TRUE OF THE ROWS ABOVE - 0089's rule, which exists because the
-- re-authored ladder left six descriptions describing a spell that no longer existed. The named
-- placeholders resolve from the spell's own outcome set, so they cannot drift from the seed:
--
--   {damage_min} / {damage_max}     the authored band, pre-MAG-scaling (in_game_screen.cpp:3556)
--   {status_duration}               the outcome's duration_ms, rendered as text
--   {magic_protection_pct}          the child modifier row, via cache_service.cpp:409 - so Absolute
--                                   Magic Protection's tooltip reads "100%" and says immunity in the
--                                   same breath, which is the sentence the user asked for
--
-- The bands quoted are the AUTHORED ones and not the MAG-scaled ones, which is what every other
-- description in the book quotes: the cache cannot know the reader's MAG, so a scaled figure would be
-- a lie to every character but one.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.earth_shock_wave.name', 'enUS', 'Earth Shock Wave', strftime('%s', 'now') * 1000),
	('spell.earth_shock_wave.description', 'enUS',
	 'Tears a corridor of broken ground open from your feet to the target, throwing up stone and root along the whole of its length for {damage_min} to {damage_max} damage, and everything a pace to either side of the fracture takes half as much. The ground at the far end heaves hardest, and is struck three times over.',
	 strftime('%s', 'now') * 1000),

	('spell.earthworm_strike.name', 'enUS', 'Earthworm Strike', strftime('%s', 'now') * 1000),
	('spell.earthworm_strike.description', 'enUS',
	 'Something long and blind comes up through the earth beneath a single foe for {damage_min} to {damage_max} damage, and the ground it breaks catches everything a pace around them for half as much.',
	 strftime('%s', 'now') * 1000),

	('spell.absolute_magic_protection.name', 'enUS', 'Absolute Magic Protection', strftime('%s', 'now') * 1000),
	('spell.absolute_magic_protection.description', 'enUS',
	 'Seals a chosen tile against hostile magic outright, so that for {status_duration} whoever stands in it takes nothing at all from a spell. Only Cancellation will unpick it, and it will not sit alongside another ward.',
	 strftime('%s', 'now') * 1000),

	('status_effect.absolute_magic_protection.name', 'enUS', 'Absolute Magic Protection',
	 strftime('%s', 'now') * 1000),
	('status_effect.absolute_magic_protection.description', 'enUS',
	 'Hostile magic finds nothing to bite on: {magic_protection_pct}% of the harm a spell would do is turned aside, which is all of it. Only Cancellation strips it, and no other ward may be worn while it holds.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
