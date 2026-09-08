-- release: 0.1.1-alpha
-- world.db schema v92: EVERY DAMAGE BAND IN THE CATALOGUE RE-DERIVED FROM ONE CURVE OVER INT AND MANA
-- COST, replacing eight passes of hand tuning. All 21 damage spells, 26 `spell_outcomes` rows, bands
-- only - no geometry, no cap, no mana cost, no INT requirement moves.
--
-- WHY. User, 2026-09-07, after the hand-tuned ladder still had circle-order violations:
--
--   "So, if we applied a mathmatical curve to them, based on their int, and MP costs... aiming for a
--    ~160 maximum damage at 200 MAG, without taking into account status effects?"
--
-- and then, on seeing the 160 fit measured against the PvP arithmetic:
--
--   "I think that is a more fair baseline"      -- Blizzard at 200, not 160
--
-- THE 200 IS A VIABILITY THRESHOLD, NOT A DAMAGE PREFERENCE, and that is the sentence to keep. At a
-- 160 top a caster could not kill a 1067 HP warrior on one mana bar with several top spells - Blizzard
-- needed 6.7 casts and could afford 6. At 200 every spell in the catalogue can kill that target inside
-- its own mana, Blizzard in 5.3 casts of an affordable 6.
--
-- THIS FILE REPLACES A DIFFERENT 0092 that was written and discarded within the same hour: seven
-- hand-scaled bands (Meteor Strike +25%, Mass Magic Missile +45%, five cuts of 25%). That file was
-- never applied to any database and never left this task. It is recorded here because its seven
-- figures were quoted in chat and a later reader may find them: THEY ARE SUPERSEDED, and none of them
-- survives into the statements below.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE CURVE, AND ITS TWO CONSTANTS.
--
--   target_damage(spell) = k * (required_int * mana_cost) ^ a
--
-- fitted through the two anchors the user settled, read out of the LIVE v91 rows:
--
--   magic_missile   required_int  12, mana_cost   8   ->    12      the floor
--   blizzard        required_int 195, mana_cost 170   ->   200      the ceiling
--
--   a = ln(200 / 12) / ln(33150 / 96) = 0.481382
--   k = 12 / 96 ^ a                   = 1.333375
--
--   anchor check: magic_missile 12.0000, blizzard 200.0000 - both exact, as a two-point fit must be.
--
-- ONE INPUT, NOT TWO. `required_int * mana_cost` is a single product, so the curve cannot express
-- "expensive but low INT" differently from "cheap but high INT". That is a real limitation and it costs
-- nothing today only because the two columns happen to rise together across the whole catalogue.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. WHY THE RESULT HAS ZERO CIRCLE-ORDER VIOLATIONS, AND WHY THAT IS NOT AUTOMATIC.
--
-- The claim usually made for this fit is that the curve is strictly increasing in its input, so the
-- output cannot invert. THAT IS ONLY HALF AN ARGUMENT: it proves the ladder is sorted by
-- `required_int * mana_cost`, and what the user wants is a ladder sorted by CIRCLE. Those agree only
-- if the product is itself monotone in circle, which is a property of the seeded content and not of
-- the arithmetic. Checked, across all 21 damage spells:
--
--   c0     96 | c1    360 | c2    702 | c3   1122 1216 1224 | c4   1800 2024 2304
--   c5   2900 3300 3540 | c6   4355 6000 6930 | c7  11070 12600 14160 | c8  19200 26560 | c9  33150
--
-- STRICTLY INCREASING WITH NO CROSSING - every circle's products sit entirely above the previous
-- circle's. So the zero is earned twice: once by the curve and once by the content. IF A LATER SPELL IS
-- SEEDED WHOSE INT-BY-MANA PRODUCT STRADDLES A CIRCLE BOUNDARY, THIS FILE'S GUARANTEE DIES WITH IT and
-- the curve will faithfully produce an inversion. Re-run the check above before adding one.
--
-- Measured on the resulting bands: 0 violations across all 210 spell pairs.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. WHAT WAS MEASURED, AND HOW THE BANDS WERE SOLVED BACKWARDS.
--
-- The target is PER-TARGET EXPECTED DAMAGE AT 200 MAG on a victim standing on the aim tile, with no
-- magic protection - the measure every table this session has used. It was derived by simulating the
-- resolver's own order of operations (roll_outcome_magnitude, roll_strike_points,
-- collect_strike_footprint, collect_outcome_tiles, collect_line_tiles, splash_scaled_magnitude, and all
-- three hit caps) rather than by hand, because the caps and the direct-versus-splash split make the
-- closed form wrong for eight of the 21.
--
-- Then, per spell: `multiplier = target / measured_now`, and both band endpoints scale by it.
-- THE SCALING IS EXACT RATHER THAN APPROXIMATE because `magnitude_bonus` is 0 on all 26 damage rows and
-- `scale_percent_per` is a uniform 0.33333 - so expected damage is strictly linear in the band, and
-- nothing else in the pipeline has to be re-derived.
--
-- Rounded OUTWARD (min down, max up), the rule every band in 0090, 0091 and this session has used.
-- Re-simulated afterwards: 19 of 21 land within 1.3% of target, energy_bolt at +2.7% and magic_missile
-- at +4.1%. THE TWO WORST ARE THE TWO SMALLEST BANDS and the cause is the rounding, not the fit - a
-- half-point of outward rounding is 4% of a 4-11 band and 0.4% of a 67-118 one. Left alone: the floor
-- spell being a fraction generous is the harmless direction, and a third rounding rule to fix it would
-- cost more than it buys.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE WHOLE TABLE. `now` and `landed` are the simulated per-target figures either side of this file.
--
--   spell                 circ  INT  mana     now  target  mult    band          landed
--   magic_missile          c0    12     8    11.7    12.0  1.025   4-10   -> 4-11     12.5
--   energy_bolt            c1    24    15    16.7    22.7  1.360   6-14   -> 8-20     23.3
--   fire_ball              c2    26    27    22.5    31.3  1.390   8-19   -> 11-27    31.6
--   tremor                 c3    33    34    27.5    39.2  1.425   12-21  -> 17-30    39.1
--   fire_strike            c3    34    36    30.0    40.9  1.363   12-24  -> 16-33    40.8
--   lightning_arrow        c3    38    32    40.0    40.7  1.018   16-32  -> 16-33    40.8
--   triple_energy_bolt     c4    45    40    37.4    49.2  1.316   8-13   -> 10-18    49.7   two rows
--   lightning              c4    46    44    58.3    52.1  0.893   26-44  -> 23-40    52.5
--   chill_wind             c4    48    48    39.2    55.4  1.415   18-29  -> 25-42    55.8
--   lightning_bolt         c5    50    58    61.7    61.9  1.003   28-46  -> 28-47    62.5
--   mass_lightning_arrow   c5    60    55   112.5    65.9  0.586   9-18   -> 5-11     66.4
--   ice_strike             c5    60    59    45.0    68.1  1.515   21-44  -> 31-67    67.8
--   energy_strike          c6    67    65    49.3    75.3  1.528   12-23  -> 18-36    75.6
--   mass_fire_strike       c6    75    80   146.5    87.8  0.600   28-55  -> 16-33    86.7   two rows
--   mass_chill_wind        c6    77    90    66.6    94.1  1.413   29-51  -> 40-73    94.2
--   lightning_strike       c7   123    90    74.3   118.0  1.588   18-35  -> 28-56   117.3
--   bloody_shock_wave      c7   105   120    85.3   125.5  1.472   25-43  -> 36-64   125.2  two rows
--   mass_ice_strike        c7   118   120    61.1   132.8  2.173   20-38  -> 43-83   132.9
--   meteor_strike          c8   160   120   100.8   153.8  1.525   44-77  -> 67-118  154.1
--   mass_magic_missile     c8   166   160    70.0   179.8  2.567   18-32  -> 46-83   179.8
--   blizzard               c9   195   170   117.0   200.0  1.709   22-34  -> 37-59   200.2  THREE rows
--
-- BIGGEST MOVERS UP: mass_magic_missile x2.57, mass_ice_strike x2.17, blizzard x1.71, lightning_strike
-- x1.59. BIGGEST DOWN: mass_lightning_arrow x0.59 and mass_fire_strike x0.60, the two spells the
-- hand-tuned ladder had left as its outliers. THREE BARELY MOVE - magic_missile x1.03, lightning_bolt
-- x1.00, lightning_arrow x1.02 - which is the honest compliment to the hand tuning: the bottom of the
-- ladder was already where an INT-and-mana curve wants it. (Under the earlier 160 fit the three
-- stationary spells were meteor_strike, mass_fire_strike and blizzard instead; the steeper exponent the
-- 200 anchor produces lifts the top hard and leaves the floor almost still, so WHICH spells sit still
-- is a property of the anchor, not a stable fact about the catalogue.)
--
-- ---------------------------------------------------------------------------------------------------
-- 5. THE AUTHORED BAND IS NO LONGER A LEGIBLE MEASURE OF A SPELL'S STRENGTH.
--
-- Stated loudly because it will read as a mistake:
--
--   mass_lightning_arrow   c5    band  5-11
--   fire_strike            c3    band 16-33
--
-- A CIRCLE-5 SPELL NOW AUTHORS A SMALLER BAND THAN A CIRCLE-3 ONE, and both are correct. Mass Lightning
-- Arrow lands five guaranteed direct hits on a target on the anchor (scatter 0 stacks every strike
-- there, and its cap is 5); Fire Strike lands one. The curve fits the PER-TARGET TOTAL, so the band is
-- now that total divided by the spell's own multiplicity. WHAT A SPELL DOES IS THE `landed` COLUMN IN
-- SECTION 4, NEVER THE BAND. Anyone comparing two bands directly after this file will draw a false
-- conclusion, and the more multi-strike spells are added the more false it gets.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. FOUR SPELLS CARRY THE BAND ON MORE THAN ONE DAMAGE OUTCOME. BLIZZARD CARRIES IT ON THREE.
--
-- The trap that has now caught this project four times, so it is enumerated rather than remembered.
-- Surveyed over all 26 damage rows:
--
--   blizzard            o1 k1 line   o2 k6 chill   o3 k1 area   o4 k1 aimed tile     THREE damage rows
--   mass_fire_strike    o1 k1 aimed  o2 k1 strikes  o3 k6 burn                        two
--   bloody_shock_wave   o1 k1 line   o2 k1 area                                       two
--   triple_energy_bolt  o1 k1 aimed  o2 k1 strikes                                    two
--   (the other 17 spells carry exactly one damage row each)
--
-- Every statement below keys on `kind = 1` and never on an ordinal, so all of a spell's damage rows
-- move together and none of its riders move at all. THE RIDERS THAT ARE DELIBERATELY LEFT ALONE:
-- Meteor Strike's and Mass Fire Strike's burn (status 7, magnitude 10-10), Blizzard's, Chill Wind's,
-- Mass Chill Wind's, Ice Strike's and Mass Ice Strike's chill (status 1, magnitude 0-0). The user
-- ruled status effects out of the curve, so their magnitudes are not curve outputs and must not be
-- swept along by it.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. WHAT THE CURVE PRICES AT ZERO, BY THE USER'S RULING.
--
--   STATUS EFFECTS. "without taking into account status effects" - explicit. Mass Chill Wind, Chill
--   Wind, Ice Strike, Mass Ice Strike, Blizzard, Meteor Strike and Mass Fire Strike all carry riders
--   and the curve values them at nothing. Mass Ice Strike and Mass Chill Wind get the same target as a
--   pure-damage spell of the same INT and mana, so in play they are worth strictly more than the
--   ladder says.
--
--   AREA. Not raised by the user, and it follows from the same sentence. Mass Magic Missile covering a
--   3x3 and Meteor Strike hitting one tile are fitted to the same curve; against a group, Mass Magic
--   Missile is worth several times its number. THE LADDER IS A SINGLE-TARGET LADDER and the word
--   "mass" in a spell's name is now uncompensated upside.
--
-- Both are RECORDED AND NOT CORRECTED FOR, on instruction. They are the two places this fit will be
-- found wanting first, and naming them here is cheaper than rediscovering them.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. THE CORRIDOR SPELLS: WHICH CAST COUNTS AS >>THE<< CAST, AND WHY IT CHANGES THEIR BANDS.
--
-- Blizzard and Bloody Shock Wave are the only two spells whose per-target damage depends on WHERE THE
-- CASTER STANDS, and they are the two whose band the fit is least sure of. The cause is in
-- collect_line_tiles (world_runtime.cpp:5197) and had not been measured before this file:
--
--   THE CORRIDOR STOPS BEFORE THE AIM TILE. The walk breaks as soon as the walked tile is within
--   Chebyshev 1 of the aim - the 1999 `if ((abs(tX - dX) <= 1) && (abs(tY - dY) <= 1)) break;` - and
--   Chebyshev distance falls by exactly 1 per step, so the sequence runs ... 3, 2, 1, break. THE AIM
--   TILE IS NEVER ITSELF A WALKED STEP, except at range exactly 2, where the first resolved step
--   (line_start_tiles 2) lands on it.
--
--   Only the spine is direct; everything a step paints around itself is splash. So a target on the aim
--   tile normally takes the corridor at FIFTY PERCENT, not in full. Measured at the LIVE v91 bands:
--
--     blizzard            140 at range 2   |  117 at every other range and angle
--     bloody_shock_wave   113 at range 2   |   85 straight-line 3-10  |  57 oblique, and 57 at 11-13
--
--   BLOODY SHOCK WAVE IS WORSE TWICE OVER. Its corridor row authors radius 0, so its only spread is the
--   1999 four-arm plus, which reaches the aim tile only when the last step is ORTHOGONALLY adjacent -
--   on an oblique approach the corridor outcome MISSES ENTIRELY. And its `line_length_tiles` is 9
--   against a `cast_range_tiles` of 13, so past range 10 the walk runs out two tiles short at any angle.
--
-- THE STRAIGHT-LINE CAST AT RANGE 3-10 IS TAKEN AS THE MEASURE - the common case, and the one that
-- matches how the other 19 spells were measured. The consequence, which is the part to weigh:
--
--   blizzard  37-59   deals 200 straight, 200 oblique, and 240 at range 2 - ABOVE THE 200 ANCHOR
--   bloody    36-64   deals 125 straight, 167 at range 2, and 83 oblique or beyond range 10
--
-- IF THE USER MEANT 200 AS A HARD MAXIMUM rather than a typical, the anchor cast is the range-2 one
-- instead and exactly two statements below change: blizzard becomes 31-49 (200 at range 2, 167
-- typical) and bloody_shock_wave 27-48 (125 at range 2, 94 typical). Nothing else in the file moves,
-- because no other spell has a geometry-dependent figure. This is flagged for the user rather than
-- decided here.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. WHAT THIS FILE DOES NOT TOUCH.
--
-- `magnitude_min` and `magnitude_max` on 26 rows, and nothing else. No `radius`, `strike_count`,
-- `scatter_radius`, `splash_damage_pct`, `chance_pct`, `magnitude_bonus`, `scale_percent_per`, no cap,
-- no `mana_cost`, no `required_int`, no row in `spells` at all. The `radius >= scatter_radius` survey
-- in 0091 section 11 still stands unchanged and unfixed; the curve absorbs those spells' excess by
-- cutting their bands (mass_fire_strike to x0.60) rather than by correcting their geometry.
--
-- Re-runnable: every statement writes an absolute value and derives nothing from what is already there.

-- --- c0 -------------------------------------------------------------------------------------------
UPDATE spell_outcomes SET magnitude_min = 4, magnitude_max = 11
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'magic_missile');

-- --- c1 -------------------------------------------------------------------------------------------
UPDATE spell_outcomes SET magnitude_min = 8, magnitude_max = 20
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'energy_bolt');

-- --- c2 -------------------------------------------------------------------------------------------
UPDATE spell_outcomes SET magnitude_min = 11, magnitude_max = 27
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'fire_ball');

-- --- c3 -------------------------------------------------------------------------------------------
UPDATE spell_outcomes SET magnitude_min = 17, magnitude_max = 30
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'tremor');

UPDATE spell_outcomes SET magnitude_min = 16, magnitude_max = 33
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'fire_strike');

UPDATE spell_outcomes SET magnitude_min = 16, magnitude_max = 33
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_arrow');

-- --- c4 -------------------------------------------------------------------------------------------
-- Both damage outcomes (section 6): the aimed hit and the three scattered strikes.
UPDATE spell_outcomes SET magnitude_min = 10, magnitude_max = 18
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'triple_energy_bolt');

UPDATE spell_outcomes SET magnitude_min = 23, magnitude_max = 40
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning');

UPDATE spell_outcomes SET magnitude_min = 25, magnitude_max = 42
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'chill_wind');

-- --- c5 -------------------------------------------------------------------------------------------
UPDATE spell_outcomes SET magnitude_min = 28, magnitude_max = 47
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_bolt');

-- 5-11 is CORRECT and is the smallest band in the file: five guaranteed direct hits (section 5).
UPDATE spell_outcomes SET magnitude_min = 5, magnitude_max = 11
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_lightning_arrow');

UPDATE spell_outcomes SET magnitude_min = 31, magnitude_max = 67
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'ice_strike');

-- --- c6 -------------------------------------------------------------------------------------------
UPDATE spell_outcomes SET magnitude_min = 18, magnitude_max = 36
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'energy_strike');

-- Both damage outcomes (section 6). The burn rider at 10-10 is excluded by `kind = 1`.
UPDATE spell_outcomes SET magnitude_min = 16, magnitude_max = 33
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_fire_strike');

UPDATE spell_outcomes SET magnitude_min = 40, magnitude_max = 73
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_chill_wind');

-- --- c7 -------------------------------------------------------------------------------------------
UPDATE spell_outcomes SET magnitude_min = 28, magnitude_max = 56
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_strike');

-- Both damage outcomes (section 6). Band chosen on the straight-line cast (section 8).
UPDATE spell_outcomes SET magnitude_min = 36, magnitude_max = 64
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'bloody_shock_wave');

UPDATE spell_outcomes SET magnitude_min = 43, magnitude_max = 83
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_ice_strike');

-- --- c8 -------------------------------------------------------------------------------------------
UPDATE spell_outcomes SET magnitude_min = 67, magnitude_max = 118
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'meteor_strike');

UPDATE spell_outcomes SET magnitude_min = 46, magnitude_max = 83
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_magic_missile');

-- --- c9 -------------------------------------------------------------------------------------------
-- ALL THREE damage outcomes (section 6): the corridor, the area and the aimed tile. The chill rider
-- (o2, kind 6) is excluded by `kind = 1`. Band chosen on the straight-line cast (section 8).
UPDATE spell_outcomes SET magnitude_min = 37, magnitude_max = 59
WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'blizzard');
