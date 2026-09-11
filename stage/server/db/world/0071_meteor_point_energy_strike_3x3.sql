-- release: 0.1.1-alpha
-- world.db schema v71: METEOR STRIKE stops being a flat 5x5 and becomes what its art has always drawn -
-- ONE impact at the aimed tile, plus a reduced splash around it. ENERGY STRIKE's damage box narrows from
-- 5x5 to 3x3. Both are data only: no column is added, no resolver changes, and every column touched has
-- been read by the server since 0055.
--
-- WHY. User, 2026-09-07 (design/plans/spells.md 4.49), on the audit finding that the area a spell DAMAGES
-- and the area it DRAWS have drifted apart across the eight F2 spells:
--
--     "Meteor strike should be a point with splash damage."
--     "energy strike - should have a 3x3 damage area with splash damage per strike."
--
-- Meteor Strike was the worst mismatch of the eight and it is the only one this file can close in full.
-- 0069 already moved it to beat mode 2 - ONE falling `meteor_strike` projectile, then fire_aura_ring plus
-- fire_explosion, drawn once at the aim - so the player sees a single meteor land on a single tile while
-- twenty-five tiles take the full 25..102. The picture was corrected and the damage was not; this is the
-- other half.
--
-- ---------------------------------------------------------------------------------------------------
-- METEOR STRIKE: FROM ONE AREA OUTCOME TO ENERGY BOLT'S SHAPE.
--
-- Energy Bolt has been an aimed hit plus a splash since 0059 and is the settled, played, reviewed form of
-- "a point that also hurts what stands beside it". Meteor takes the same shape, with the one difference
-- the spell forces: Meteor is GROUND-aimed (`spells.target_kind` 2, because 1999's Type 21 has no aimed
-- entity for a click to mean), so its aimed outcome is `target_tile` (2) and not Energy Bolt's
-- `target_entity` (1). The two are IDENTICAL in the resolver - collect_outcome_tiles pushes {aim_x, aim_y}
-- for both (world_runtime.cpp:5056) and only `create_item` ever distinguishes them (world_runtime.cpp:5947)
-- - so this is a truthfulness change, not a behavioural one, and it matches Lightning Bolt's aim-tile row.
--
--                         before                       after
--   ordinal 1   area_around_target, radius 2   ->   target_tile, radius 0      THE STRIKE
--   ordinal 2   (did not exist)                ->   area_around_target, r 1    THE SPLASH
--
-- THE MAGNITUDE IS SPLIT, NOT REPLACED, and the arithmetic is the whole justification. The one 1999 triple
-- Meteor has is `7 12 18` - seven dice of twelve, plus eighteen - which 0068 seeded as the range 7..84 with
-- the bonus held separate, a band of 25..102. That single roll is divided by ITS OWN DICE COUNT, four to
-- the strike and three to the splash, with the guaranteed floor staying whole on the strike:
--
--   the strike (ordinal 1)   4d12 + 18   range  4..48, bonus 18   ->   22..66
--   the splash (ordinal 2)   3d12        range  3..36, bonus  0   ->    3..36
--
-- THE AIMED TILE TAKES BOTH, because `area_around_target` includes its own centre (the rectangle walk at
-- world_runtime.cpp:5041 runs the full square) and Meteor's `max_hits_per_target_per_tick` is 0, which is
-- uncapped. This is exactly what 0059 recorded of Energy Bolt - "damage, twice (aimed, then splash)".
-- So on the tile the player clicked:
--
--   before   25..102, mean 63.5        after   25..102, mean 63.5
--
-- Bounds identical, mean identical, and no number in this file was invented. The stat scaling is linear in
-- the roll (roll_outcome_magnitude multiplies the ROLL and adds the bonus after), so the conservation holds
-- at every MAG value too - to within one point of rounding, since two lround calls replace one.
--
-- WHAT DOES CHANGE, STATED RATHER THAN LEFT TO BE FOUND:
--
--  1. THE DAMAGED AREA SHRINKS FROM 25 TILES TO 9. That IS the user's instruction - a point with splash is
--     not a 5x5 - and it is the mismatch the audit measured. It is nonetheless a real reduction in a
--     169-INT, 40,000-cost spell's reach, so it is named here rather than buried in the diff. Reversible in
--     one UPDATE if the reach is wanted back at 5x5 with the split kept.
--  2. THE NEIGHBOURS TAKE FAR LESS: 3..36 where they took 25..102. "Reduced damage" is what a splash is,
--     and the strike keeping the whole +18 floor is what makes the aimed tile unambiguously the stronger.
--  3. THE ROLL'S SHAPE TIGHTENS. Two uniform rolls summed is not one uniform roll: the aim tile's 25..102
--     now clusters toward 63.5 rather than being flat across the band. The bounds and the mean are exact;
--     the curve is not, and it is the unavoidable cost of splitting one roll in two. 0055's rule is that
--     data declares the RANGE and code owns the curve, so this is worth saying out loud: authoring two
--     outcomes on one tile is the one way data does move a curve.
--  4. THE SPLASH NO LONGER PAYS EXPERIENCE, and this is the judgement call in the file. 0068's deviation 1
--     gave the whole area-only family `grants_experience 1` on one stated ground: "'splash never pays'
--     describes a splash that accompanies a roll that does. Where the area is the only outcome, it pays."
--     Meteor's area is no longer its only outcome, so the exception it was granted lapses and the original
--     rule applies again - ordinal 1 pays, ordinal 2 does not, exactly as Energy Bolt, Fire Ball, Fire
--     Strike, Triple Energy Bolt and Mass Fire Strike all do. The consequence is concrete: a creature
--     killed by the splash alone now grants nothing. Reversible in one UPDATE; flagged because the user is
--     playing this spell and will notice.
--
-- emits_beats: THE METEOR DRAWS, THE SPLASH DOES NOT. Ordinal 2 takes mode 0, which is Energy Bolt's splash
-- exactly (0063) and the four Type 3 splashes beside it (0069). Ordinal 1 moves from mode 2 to mode 1, and
-- that is a RESTATEMENT rather than a change: mode 2 means "exactly one beat, at the aim tile", and an
-- outcome whose entire footprint IS the aim tile emits exactly that beat under mode 1 anyway. Both paths
-- bounds-check the tile and both anchor through occupant_of_tile, so the wire is byte-identical
-- (world_runtime.cpp:5534 against 5623). Mode 1 is written because it is the mode 0069 gave every
-- single-tile row - Lightning Bolt's and Bloody Shock Wave's aim tiles included - and mode 2 on a one-tile
-- footprint reads as a collapse of something that was never spread.
--
-- `spells.area_x_tiles` / `area_y_tiles` GO FROM 2 2 TO 1 1. These are the CLIENT's ground preview and are
-- never read by the resolver (world_runtime.cpp:5036 says so explicitly), which is precisely why they have
-- to be moved by hand: leaving a 5x5 preview over a 3x3 footprint would re-create the drawn-versus-damaged
-- mismatch this file exists to close, pointing the other way. 1/1 previewing a 3x3 splash is Energy Bolt's
-- own authoring, which carries the same comment in 0059.
--
-- ---------------------------------------------------------------------------------------------------
-- ENERGY STRIKE: THE HALF THAT IS DATA, AND THE HALF THAT IS DELIBERATELY LEFT UNDONE.
--
-- The user asked for "a 3x3 damage area with splash damage per strike". That is two requests and only one
-- of them is expressible.
--
--   THE SIZE IS DATA and lands here: `radius` 2 -> 1 turns the 5x5 into the 3x3 that was asked for, and
--   `area_x_tiles` / `area_y_tiles` follow it from 2 2 to 1 1 so the preview matches. Its magnitude is
--   UNTOUCHED (7..42 + 17, a band of 24..59): the request was about shape, and re-banding a spell whose
--   numbers trace to Magic.cfg #60 on the strength of a size change would be inventing.
--
--   "SPLASH DAMAGE PER STRIKE" IS NOT WRITTEN AND IS NOT APPROXIMATED. It needs the multi-strike shape of
--   spells.md 4.48 - `strike_count` plus `scatter_radius`, with `radius` becoming each strike's own splash
--   - which is a PROPOSAL the user has not approved and a resolver change as well as a schema one. This
--   file adds no such column and fakes no such behaviour: a second area outcome at a bigger radius would
--   LOOK like a per-strike splash in a changelog and be a plain wider box in play, which is exactly the
--   kind of near-miss 4.48 warns is expensive to unwind. Energy Strike is seeded at 3x3 and stops there;
--   its splash arrives with multi-strike or not at all.
--
-- Its beat mode is UNTOUCHED at 2 - one arcane burst at the aim, `count 8` and `spread.radius 1.5` in the
-- client's own art (0069) - and a narrower footprint does not change a mode that emits one beat regardless.
--
-- ---------------------------------------------------------------------------------------------------
-- WHAT THIS FILE DELIBERATELY DOES NOT TOUCH.
--
--   ICE STRIKE      is already what 4.49 asks for: one 5x5 damage area plus its `chilled` rider over the
--                   same tiles, and no splash. The user approved 5x5 in place of the 4x4 first named (an
--                   even-sided box is not expressible - `radius` is a HALF-extent). Its only fault is that
--                   the ART draws a ~3.5-tile burst inside the 5x5, which is a client-side correction and
--                   is already dispatched. NO SQL IS OWED, and seeding a size change here would fight it.
--   LIGHTNING STRIKE is already correct at 5x5 (the user approved 5x5 for its "4x4" too). Only its
--                   splash-per-strike is missing, and that is 4.48 again - see Energy Strike above.
--   BLIZZARD        untouched, as every migration since 0055 has left it: hand-tuned by eye and signed off.
--   EVERY OTHER SPELL is unmentioned. The two UPDATE statements below name their spells explicitly and the
--                   INSERT resolves its set through `spells.spell_name`, so no row outside the two can move.
--
-- ---------------------------------------------------------------------------------------------------
-- RE-RUNNABLE, and keyed on `spell_name` the way 0069 chose for the same reason: outcome ids are internal
-- plumbing and set ids say nothing about which spell they mean, so a reader can check every statement here
-- against the two names in the header. Outcome id 159 is the next free one - 0068 seeded 120..158 and the
-- live world.db (schema v70) was read to confirm 158 is still the maximum before this number was taken. The
-- INSERT carries ON CONFLICT(id) so a second application converges rather than duplicating the splash.

-- ---------------------------------------------------------------------------------------------------
-- 1. THE CLIENT'S GROUND PREVIEW, moved to the footprint each spell now actually covers: 1/1 is a 3x3.

UPDATE spells
SET area_x_tiles = 1,
    area_y_tiles = 1
WHERE spell_name IN ('meteor_strike', 'energy_strike');

-- ---------------------------------------------------------------------------------------------------
-- 2. METEOR STRIKE, ordinal 1: the 5x5 area becomes the aimed TILE, and takes four of the seven dice plus
-- the whole guaranteed floor. Beat mode 1 restates the one beat mode 2 already emitted (header).

UPDATE spell_outcomes
SET target = 2,
    radius = 0,
    magnitude_min = 4,
    magnitude_max = 48,
    magnitude_bonus = 18,
    grants_experience = 1,
    emits_beats = 1
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'meteor_strike');

-- ---------------------------------------------------------------------------------------------------
-- 3. METEOR STRIKE, ordinal 2: THE SPLASH. The remaining three dice, no floor, no experience, undrawn.
-- Every other column is Energy Bolt's splash verbatim - chance 100, roll_group 0 (always applies), the
-- MAG / 3.3 scaling every damage row in the catalog carries, and no typed reference of any kind.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            roll_group, roll_weight,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, item_id, status_effect_id, creature_id, quantity,
                            grants_experience, emits_beats)
SELECT 159, outcome_set_id, 2, 1, 3, 1, 100,
       0, 1,
       3, 36, 0,
       5, 0, (1.0 / 3.3),
       0, 0, NULL, NULL, NULL, 1,
       0, 0
FROM spells
WHERE spell_name = 'meteor_strike'
ON CONFLICT(id) DO UPDATE SET
	set_id = excluded.set_id,
	ordinal = excluded.ordinal,
	kind = excluded.kind,
	target = excluded.target,
	radius = excluded.radius,
	chance_pct = excluded.chance_pct,
	roll_group = excluded.roll_group,
	roll_weight = excluded.roll_weight,
	magnitude_min = excluded.magnitude_min,
	magnitude_max = excluded.magnitude_max,
	magnitude_bonus = excluded.magnitude_bonus,
	scale_stat = excluded.scale_stat,
	scale_floor = excluded.scale_floor,
	scale_percent_per = excluded.scale_percent_per,
	duration_ms = excluded.duration_ms,
	tick_ms = excluded.tick_ms,
	item_id = excluded.item_id,
	status_effect_id = excluded.status_effect_id,
	creature_id = excluded.creature_id,
	quantity = excluded.quantity,
	grants_experience = excluded.grants_experience,
	emits_beats = excluded.emits_beats;

-- ---------------------------------------------------------------------------------------------------
-- 4. ENERGY STRIKE, ordinal 1: 5x5 -> 3x3, and NOTHING ELSE. Its magnitude, its beat mode and its
-- experience grant all stay exactly as 0068 and 0069 left them (header).

UPDATE spell_outcomes
SET radius = 1
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'energy_strike');
