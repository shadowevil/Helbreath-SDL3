-- release: 0.1.1-alpha
-- world.db schema v98: CELEBRATING LIGHT - the fourth "data only" spell of decision 4.50, and the
-- FIRST SPELL IN THE CATALOGUE THAT DOES NOTHING MECHANICAL - plus the two corrections 0095 wrote
-- down as open and could not settle from the schema alone. Content only: no column is added,
-- dropped, renamed or re-typed, no constraint changes, and nothing moves except the two values this
-- file exists to move.
--
-- READ THIS FIRST IF YOU ARE LOOKING AT THE CELEBRATING LIGHT ROWS AND WONDERING WHAT IS MISSING:
-- nothing is. Its outcome row is `kind 0 none` - no damage, no heal, no status, no pool, no field.
-- It applies NOTHING to ANYBODY, by design, and it is the only row in `spell_outcomes` of which that
-- is true. Every other spell in the book does something to somebody; this one is a firework. A
-- future reader who "fixes" it by giving it a magnitude, a status or an outcome kind that resolves
-- has deleted the entire spell. User, 2026-09-07 (spells.md 4.50 item 4, #14, INT 25):
--
--   "just that, a firework spell. It must match the original, no damage just visual and sound."
--
-- ---------------------------------------------------------------------------------------------------
-- 1. WHY IT COULD NOT SHIP IN 0095, AND WHAT CHANGED.
--
-- 0095 section 7 measured the failure rather than assuming it, and the finding was that the engine
-- accepted a cosmetic spell perfectly and still produced silence:
--
--   1. `spells.outcome_set_id` NULL loaded clean - no warning at all.
--   2. The resolver ran over zero outcomes and still broadcast `spell_cast_resolved`.
--   3. BUT THE BROADCAST CARRIED ZERO BEATS, and the client's sprite AND its `sounded` flag both live
--      inside `for (const spell_beat& beat : resolved.beats)`. No beats meant no picture and no
--      sound: precisely the two things this spell exists to produce.
--
-- And the obvious workaround - one `kind 0 none` outcome that collects a tile and draws without
-- applying anything - was refused by the boot validator, which dropped every `none` row with "kind
-- 'none' does nothing". So 0095 left the spell out and wrote the rows down here instead of shipping
-- a row that would cost 20 mana, end its own wind-up and produce nothing at all.
--
-- THE SERVER HAS SINCE MADE THE CHANGE, and it was read off the code before this file was written
-- rather than taken on report:
--
--   spell_service.cpp:55-67      `outcome_fault`'s `none` case is now CONDITIONAL: a `none` row is
--                                legal exactly when `cosmetic_outcome_draws(outcome.beat_mode)` -
--                                that is, when its beat mode is per_tile or single_at_aim. The
--                                comment there names this spell and says "do not re-tighten this".
--   world_runtime.cpp:9195-9210  the apply switch carries an explicit `none` case that breaks
--                                silently. It is NOT the `default` - the default says "has no
--                                resolver yet", which would be a lie here and would send a later
--                                reader hunting for a resolver that must never exist.
--   spell_service.cpp:1087-1108  a self-test pins BOTH halves: a `none` row that draws is legal, and
--                                a `none` row with `emits_beats 0` is still dropped. The second half
--                                is why this file's `emits_beats` is load-bearing (section 2).
--
-- So the rows below are 0095 section 7's own, with the two id changes section 3 explains.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. `emits_beats` 2 IS THE ONLY COLUMN ON THIS SPELL THAT MUST NOT CHANGE.
--
-- Everything else on the Celebrating Light rows is a number that could be tuned. `emits_beats` is
-- not: it is the difference between a firework and a 20-mana no-op.
--
--   emits_beats 0 (none)           the boot validator DROPS the row, the set is emptied, and the
--                                  spell is back to exactly the silence 0095 measured.
--   emits_beats 1 (per_tile)       would work, but the footprint is a single tile at radius 0, so it
--                                  is one beat either way - and it would break the moment anyone
--                                  widened the radius, drawing nine fireworks for one cast.
--   emits_beats 2 (single_at_aim)  ONE beat at the aim, taken from OUTSIDE the tile sweep, so it is
--                                  independent of the footprint and of whether anybody is standing
--                                  there. This is the mode.
--
-- AN EMPTY AIM TILE STILL DRAWS, which is what makes this a firework rather than a spell you have to
-- aim at a person. world_runtime.cpp:7617-7620 states it directly: "An EMPTY in-bounds aim is not a
-- special case at all - anchor 0 is 'nobody is standing here', the beat draws, and the cast
-- legitimately hurts no one." The only case that draws nothing is an aim off the map.
--
-- THE ART IS AUTHORED AND THE display_id RESOLVES. `data/spells.json` carries a `celebrating_light`
-- entry: a two-layer `spark_fountain` / `spark_fountain_alt` burst, three positions per layer,
-- scattered and jittered, at spawn heights 140 and 155. It is a firework in the asset as well as in
-- the sentence. (Read from the working snapshot of that file at
-- `working/.claude-working/fire-research/spells.json`; that snapshot is from 2026-07-26 and is
-- therefore evidence that the entry EXISTS, not that its layers are still exactly these.)
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE IDS MOVED SINCE 0095 WROTE THEM DOWN, AND THAT IS THE COST OF A PENDING ROW.
--
-- 0095 section 7 reserved `spell_outcome_sets` id 50 and left the outcome id unstated. 0097 landed
-- first and took 50-53 for Hold Person, Paralyze, Berserk and Inhibition Casting, and 195-202 in
-- `spell_outcomes`. So the pending rows are re-numbered here rather than copied blind:
--
--   spell_outcome_sets   50 (as written in 0095)  ->  54   (49 live, 50-53 taken by 0097)
--   spell_outcomes       unstated                 ->  203  (194 live, 195-202 taken by 0097)
--
-- Nothing else about the pending rows changed. Recorded because "the header said 50" is exactly the
-- kind of discrepancy a later reader would otherwise take for a mistake in one file or the other.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE PAGE IT LANDS ON, AND THE ONE PAGE THAT IS NOW CLOSED.
--
-- Circle 1, between Energy Bolt (INT 24) and Defense Shield (INT 26), taking that page from three
-- rows to four. Counted on the live rows at schema 96 with 0097's four applied on top, not projected:
--
--   circle    live v96   + 0097      + THIS FILE
--   c0            3          3            3
--   c1            3          3            4    <- celebrating_light
--   c2            5          6            6
--   c3            5          6            6
--   c4            6          6            6
--   c5            7          8            8    <- FULL. See below.
--   c6            4          4            4
--   c7            6          6            6
--   c8            2          3            3
--   c9            2          2            2
--   total        43         47           48
--
-- CIRCLE 5 IS FULL AT EIGHT and this file does not touch it. The spell book page holds eight rows; c5
-- reached its eighth when 0097 seeded Berserk there. Nothing may be placed in circle 5 again without
-- moving something out of it first, and a later migration that adds a ninth would overflow the page
-- rather than fail - there is no constraint that catches it. Stated here because this is the file in
-- which c5 first has no slack at all.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. CORRECTION ONE: `earthworm_strike.beat_step_ms` 28 -> 0. 0095's OPEN QUESTION, ANSWERED.
--
-- 0095 section 5 flagged this value as "a known open value rather than a number nobody ever
-- questioned". Earthworm Strike took 28 because it copies Energy Bolt's shape, and Energy Bolt is one
-- of the four spells 0076/0083 sped from 42 to 28 PRECISELY BECAUSE SOMETHING CROSSES THE GROUND. The
-- schema could not settle whether a worm does: `data/spells.json` lives inside a compressed .hba and
-- no query can read it.
--
-- THE CLIENT READ IT. Earthworm Strike authors NO `projectile` AND NO `spawn_point` - the schema's
-- "NEITHER" case, four impact layers all placed at the aim. Nothing leaves the caster and nothing
-- falls from above; the ground simply opens under the victim.
--
-- 4.51 IS THEN UNAMBIGUOUS: "`beat_step_ms` is 0 for any spell whose projectiles do not travel from
-- the caster", and "the discriminator is the ART, per 4.33a - the client's `travels_from_caster` /
-- `spawn_point` already says which kind a spell is, and it is the only place that knows. The
-- server's number is DERIVED from it." A 28 here charges a thirteen-tile cast for a journey nothing
-- makes: at Chebyshev 13 that is 364 ms of delay before a worm that was always going to erupt where
-- it was aimed.
--
-- CONTRAST, so the pair is not conflated later: Energy Bolt's own 28 STAYS. 4.51 says it explicitly -
-- "Setting a faller to 0 is a correction of kind, not a tuning of degree, and the two must not be
-- conflated in a changelog." Energy Bolt authors `projectile: magic_missile` with a `spawn_offset`
-- and really does fly. This file changes ONE spell's ramp and no other.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. CORRECTION TWO: `absolute_magic_protection` gets its own aura - `spin_slash` -> `magic_protect`.
--
-- 0095 section 3 seeded `spin_slash`, which is MAGIC PROTECTION's aura, and said so at the time: "a
-- knowing compromise rather than a copy-paste", taken because the five ids already in use were the
-- only ones that file could VERIFY existed, and an unknown id draws nothing at all with only a
-- client-side warning. The cost it named was exactly the one that matters here - a spell called
-- ABSOLUTE Magic Protection that looks identical to the ordinary one.
--
-- THE CLIENT HAS IDENTIFIED THE RIGHT SHEET: `magic_protect`. A blue-violet body-scale barrier
-- bubble, and already Magic Protection's own cast impact, so the ward a character wears and the cast
-- that laid it become one visual language instead of two unrelated pictures. Corroborated on the
-- 2026-07-26 snapshot of `data/effects.json`, which carries `id: magic_protect`, sheet
-- `sprites/effects/magic_protect`, 14 frames at 70 ms, 471x232 - a body-scale sheet, not a ground
-- burst. `status_effects.display_id` is an EFFECT id and not a spell id, which is what makes this the
-- right table: the client feeds it straight to `m_effects.window_of(display_id, ...)`
-- (in_game_screen.cpp:2467).
--
-- AND THE WARNING THAT COMES WITH IT, recorded because it is the reason nothing else is repointed in
-- this file: EVERY UNUSED EFFECT SHEET THE CLIENT SAMPLED HAS ALL-ZERO PIVOTS - unauthored. An aura
-- pointed at one of those does not draw a centred glow, it draws a blob growing down and to the
-- right from the anchor. `magic_protect` is safe because its pivots ARE authored. DO NOT REPOINT ANY
-- OTHER `display_id` ON A GUESS; ask the client to sample the sheet first.
--
-- THE OTHER FOUR WARDS ARE UNTOUCHED. Magic Protection keeps `spin_slash` - it is that status's own
-- aura and always was - and Defense Shield, Greater Defense Shield and Arrow Protection keep
-- `fire_ring_blue`, `fire_ring` and `summon_swirl`. Only status 8 moves.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. WHAT THIS FILE DOES NOT TOUCH.
--
-- No ALTER TABLE of any kind. Exactly two existing rows are updated and both are named above:
-- `spells.beat_step_ms` on `earthworm_strike`, and `status_effects.display_id` on status 8. Nothing
-- in `spell_outcomes` is updated - the three INSERTs are new ids only. No band, cap, radius, mana
-- cost, INT requirement, duration or circle of any existing spell moves. Cancellation's outcome set
-- is not touched: Celebrating Light applies no status, so there is nothing for Cancellation to strip
-- and no tenth `remove_status` row to add. Blizzard, Energy Bolt and the other four wards are read
-- and written nowhere.

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOME SET. Named after its spell, the convention since 0055; 53 is the highest in use once
-- 0097 has applied (section 3).

INSERT INTO spell_outcome_sets (id, internal_name) VALUES
	(54, 'celebrating_light')
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name;

-- ---------------------------------------------------------------------------------------------------
-- THE SPELL. `id` is omitted (0060 put the catalog on auto-increment) and `duration_ms` is omitted
-- (0093 retired its meaning).
--
-- Magic.cfg #14: type 5, mana 20, ReqInt 25, cost 400, Category 0, Attr 0. CATEGORY 0 IS `support`
-- AND IT IS THE CORRECT READ, not a convenience: `offensive` would put a spell that can harm nobody
-- under the no-damage-zone refusal, and - more importantly - `offensive` is the flag that gates the
-- per-victim attack-permission check at world_runtime.cpp:8652. A firework must never be able to
-- brand its caster a criminal, and `category 0` is what makes that structurally true rather than
-- true by luck.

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
	('celebrating_light', 'celebrating_light', 54,
	 2, 2, 0, 0, 0,          -- direct, GROUND (it is aimed at a place, not a person), point, no
	                         -- element, SUPPORT
	 25, 0, 20, 1, 1, 1, 400,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,             -- the uniform 3-hit cap (0090); inert here, since nothing is ever hit
	 1, 1, 1, 1,             -- every relationship reachable (0082); requires_wand 1, as all 47 are
	 0, 1)                   -- beat_step_ms 0: the firework opens where it is aimed and nothing
	                         -- crosses the ground (4.51, and section 2's read of the art).
	                         -- castable_in_no_damage_zone 1 (0081): it can harm nobody, so there is
	                         -- nothing for a peace zone to refuse.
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
-- THE OUTCOME. Id 203; 202 is the highest in use once 0097 has applied (section 3).
--
-- ONE ROW, `kind 0 none`, AND EVERY OTHER COLUMN IS THE INERT VALUE FOR ITS KIND. There is no
-- magnitude because nothing is dealt, no scale because there is nothing to scale, no duration and no
-- status because nothing is applied, and `grants_experience 0` because no roll ever lands on
-- anybody. `splash_damage_pct 50` is the table default and is scoped to the `damage` kind alone
-- (spell_service.h), so it is as inert here as it is on every status row in the catalogue.
--
-- `target` 2 (target_tile) at radius 0 collects the aim tile and nothing else - but the beat is taken
-- from outside the sweep (section 2), so the footprint is not what draws the firework. It is kept at
-- one tile so that a `none` outcome can never become an expensive wide collection for no reason.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, status_effect_id,
                            grants_experience, emits_beats, splash_damage_pct)
VALUES
	(203, 54, 1, 0, 2, 0, 100,   0, 0, 0,  0, 0, 0.0,  0, 0, NULL,  0, 2, 50)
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
-- CORRECTION ONE (section 5). Scoped by `spell_name`, which is UNIQUE, so this touches exactly one
-- row or none. 28 -> 0.

UPDATE spells
SET beat_step_ms = 0
WHERE spell_name = 'earthworm_strike';

-- ---------------------------------------------------------------------------------------------------
-- CORRECTION TWO (section 6). Scoped by `internal_name`, which is UNIQUE, so this touches exactly one
-- row or none - and it names the ABSOLUTE ward, never `magic_protection`, whose own `spin_slash` is
-- correct and stays. 'spin_slash' -> 'magic_protect'.

UPDATE status_effects
SET display_id = 'magic_protect'
WHERE internal_name = 'absolute_magic_protection';

-- ---------------------------------------------------------------------------------------------------
-- THE LOCALIZATION. Namespace `spell` for the book; there is no `status_effect` pair because the
-- spell applies no status.
--
-- 0089'S RULE - every number in a description is true of the rows above - IS SATISFIED BY THERE BEING
-- NO NUMBERS. This is the one description in the book that must state an ABSENCE rather than a
-- magnitude, and it says so plainly: a player who buys it expecting a weapon has been misled by us,
-- not by the spell. No `{damage_min}` / `{damage_max}` / `{status_duration}` placeholder appears,
-- because there is no outcome for any of them to resolve from and an unresolved token would render
-- raw.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.celebrating_light.name', 'enUS', 'Celebrating Light', strftime('%s', 'now') * 1000),
	('spell.celebrating_light.description', 'enUS',
	 'Throws a fountain of coloured sparks up over a chosen spot, where it burns for a moment and goes out. It does no harm and no good to anyone standing beneath it, wards nothing, mends nothing, and is cast for no reason but the look of it.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
