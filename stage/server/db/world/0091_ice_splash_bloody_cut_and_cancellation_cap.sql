-- release: 0.1.1-alpha
-- world.db schema v91: SIX TUNING CORRECTIONS THAT ALL SHIP WITH 0090, five of them the user reading
-- 0090's projected ladder and answering it spell by spell, and one a value 0090 created that the
-- server's hit-cap fix has since made dead.
--
--   bloody_shock_wave    band 34-57 -> 25-43    -25%, BOTH damage outcomes       user
--   mass_ice_strike      radius 1 -> 0          no splash damage                 user
--   mass_ice_strike      band 18-33 -> 20-38    +15%, on top of 0090's -50%      user
--   triple_energy_bolt   band 16-26 -> 8-13     -50%, BOTH damage outcomes       user
--   energy_strike        band 11-20 -> 12-23    +15%, on top of 0090's -50%      user
--   cancellation         cap 4 -> 3             joins the uniform cap            sql, section 10
--
-- WHY. User, 2026-09-07, across five messages as they watched the ladder move:
--
--   "Ok Mass Ice Strike and Ice Strike no splash damage."
--   "Bloody Shock Wave needs to drop damage wise by 25%"
--   "Mass Ice Strike upped by 15%"
--   "Triple Energy Bolt needs to be reduced by 50%"
--   "Energy strike 15% damage increase"
--
-- Applies on top of 0090, which is authored but NOT yet deployed - the live world.db is at v89, so the
-- bands you read live are 0087's and not the ones 0090 cuts. The PM is deploying 0090, this file and
-- the server's hit-cap fix together. Sections 6 and 10 depend on that fix and say so.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE USER NAMED TWO ICE SPELLS AND ONLY ONE OF THEM HAS THE PROBLEM.
--
-- Read live before writing, because "both spells" and "one value" are very different files:
--
--   ice_strike        o1  kind 1 damage  radius 0  strikes 21  scatter 2  splash 50   ALREADY no splash
--                     o2  kind 6 status  radius 2  strikes  1  scatter 0              the chill area
--   mass_ice_strike   o1  kind 1 damage  radius 1  strikes 33  scatter 2  splash 50   THE ONE THAT MOVES
--                     o2  kind 6 status  radius 2  strikes  1  scatter 0              the chill area
--
-- Ice Strike was already given the shape the user is now asking for, so no radius statement is written
-- for it. A redundant UPDATE would be harmless to run and misleading to read: a later editor seeing both
-- spells written here would conclude both were wrong and carry that wrong belief into whatever they were
-- about to change. The row is quoted above instead, which records that it WAS checked.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE ICE SPELLS' `kind 6` ROWS KEEP THEIR RADIUS 2, DELIBERATELY.
--
-- Stated here because a later reader finding radius 2 on an ice spell AFTER a migration that removes ice
-- splash will otherwise assume it was missed.
--
-- Those rows are `apply_status` of status_effects id 1, `chilled`. Their radius is THE AREA THE CHILL IS
-- APPLIED OVER, not a damage splash - they carry no magnitude at all (magnitude_min/max are 0 on both)
-- and `splash_damage_pct` never reaches a status outcome. The user said "no splash damage"; taking the
-- chill's reach away would silently make both spells single-target for their rider, which is a second
-- change wearing the first one's name. If the user wants the chill narrowed too, that is its own file.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. `splash_damage_pct` STAYS AT 50 ON THE ICE ROW, AND THAT IS A DECISION, NOT AN OVERSIGHT.
--
-- At radius 0 the column is inert - spell_service.h says it outright, "a single-tile outcome is its own
-- impact and has no splash at all, whatever the column says" - so 50 and 0 are byte-identical in play
-- today, for damage and for `grants_experience` alike (`takes_full_payload` short-circuits on `direct`,
-- and at radius 0 every application IS direct). The question is only which number a later reader is
-- better served by. Three reasons it is 50:
--
--   50 IS THE COLUMN'S DEFAULT. `splash_damage_pct INTEGER NOT NULL DEFAULT 50` (0084, the user's own
--   "by default splash damage should offer 50% of base damage"). A row at 50 is a row that has not been
--   given a special value; it is the resting state, not a leftover.
--
--   EVERY OTHER RADIUS-0 DAMAGE ROW IN THE CATALOGUE IS ALSO 50 - ice_strike o1, mass_fire_strike o1,
--   bloody_shock_wave o1, magic_missile o1, triple_energy_bolt o1, blizzard o4. Writing 0 here would make
--   mass_ice_strike the single row in 26 that differs, which invites exactly the "why is this one odd?"
--   question the change was supposed to remove. Matching ice_strike matters most of all: the two ice
--   spells are now identical in shape, which is what the user asked for in one breath.
--
--   0 IS NOT AN INERT MARKER - IT IS A LIVE RULE, AND A TRAP. `splash_damage_pct` 0 means "the outcome
--   damages its impact tile alone, however wide its radius is". If anyone ever restores a radius to this
--   row - the user is tuning spell by spell and may - a 50 restores a working splash and a 0 restores a
--   radius that reaches tiles and deals them nothing, which reads as a resolver bug. The dead value is
--   the safe one; the "cleaned up" value is the landmine.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE ICE GEOMETRY, WHICH IS 5x AND NOT THE 9x IT LOOKS LIKE.
--
-- The general lesson here applies to five other rows (section 11), so it is worth the space.
-- `scatter_radius` 2 draws each strike uniformly from a 5x5 box (roll_strike_points rolls x and y
-- independently over [-2, +2]), so for a target standing on the aim tile:
--
--   radius 1   a strike reaches you from any of the 9 tiles within Chebyshev 1 of you      P = 9/25
--   radius 0   a strike reaches you only by landing exactly on you                         P = 1/25
--
-- The clip in collect_strike_footprint cannot alter either figure - it clips splash at the BOX edge and
-- the aim tile is the box centre - so these are exact, not modelled.
--
-- NINE TIMES FEWER APPLICATIONS, BUT EACH IS WORTH TWICE AS MUCH. Of the 9 reaching positions exactly
-- one is the strike landing ON you, a DIRECT hit at full roll; the other 8 are splash at 50 percent. So
-- expected damage per strike, in units of one rolled band B:
--
--   radius 1   (1/25)B + (8/25)(B/2)  =  5B/25  =  B/5
--   radius 0   (1/25)B                =   B/25
--
-- A ratio of exactly 5. THE 33 STRIKES WERE NEVER THE PROBLEM; 33 strikes each covering nine tiles was.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. THE THREE CHANGES TO MASS ICE STRIKE, IN ORDER, ACROSS TWO FILES.
--
-- Stated explicitly because two of them are in this file and they pull in opposite directions, which
-- reads as a contradiction without the sequence:
--
--   0090   band 36-66 -> 18-33     the user's -50%
--   0091   radius 1 -> 0           this file: no splash damage
--   0091   band 18-33 -> 20-38     this file: the user's +15%, applied to 0090's band and not 0087's
--
-- THE +15% IS AGAINST 18-33, NOT 36-66. Getting that wrong would restore most of what 0090 cut.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. WHO ACTUALLY TAMED MASS ICE STRIKE - THE CAP AND THE RADIUS ARE LARGELY THE SAME FIX TWICE.
--
-- Expected damage at 200 MAG on a centred target, 561 before 0090 and 64 after this file. It is
-- tempting to credit the radius change with the fall, and the arithmetic does not support it:
--
--   561    v89: uncapped, 11.9 applications reach, band 36-66
--    71    + 0090: the cap keeps 3 of those 11.9, and the band is halved      <- the big fall
--    64    + 0091: radius 0 drops it to 1.3 applications, then the band rises 15%
--
-- 0090's CAP DID THE OVERWHELMING MAJORITY OF THE WORK, not this file's radius change. But the reason is
-- more interesting than the credit, and it is the thing to carry forward: THE TWO FIXES TARGET THE SAME
-- EXCESS - too many applications reaching one target - so they overlap almost completely, and whichever
-- is removed second looks small. Measured against this file's own final state:
--
--   remove the cap, keep radius 0    64 -> 64    the cap now binds on 14% of casts and changes ~4%
--   keep the cap, restore radius 1   64 -> 71    the cap catches almost all of it back
--   remove BOTH                      64 -> 319   which is the state the user was complaining about
--
-- So neither is redundant and neither is decisive alone. THE CAP IS NOW DOING NEARLY NOTHING ON THIS
-- SPELL and the radius is what holds it at 64 - which means a future decision to relax the cap is safe
-- here, and a future decision to restore the radius is not. That asymmetry is the useful part.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. THE ROUNDING RULE, AND THE FACT THAT IT UNDERSHOOTS ON PURPOSE.
--
-- 0090's rule, unchanged and applied to all four bands in this file: ROUND THE BAND OUTWARD - a min down,
-- a max up - which is the only rule under which a scaled band stays as wide as the scaling found it.
--
--   bloody_shock_wave    34-57  x0.75   34x0.75 = 25.50 min down 25   57x0.75 = 42.75 max up 43
--   mass_ice_strike      18-33  x1.15   18x1.15 = 20.70 min down 20   33x1.15 = 37.95 max up 38
--   triple_energy_bolt   16-26  x0.50   16/2    =  8    exact         26/2    = 13    exact
--   energy_strike        11-20  x1.15   11x1.15 = 12.65 min down 12   20x1.15 = 23.00 exact
--
-- IT IS CONSISTENTLY A LITTLE SHORT OF WHAT THE USER ASKED FOR, and that is worth stating rather than
-- discovering. Rounding the min down always pulls the AVERAGE roll toward zero, so a cut cuts slightly
-- deeper and a rise rises slightly less. Measured on the average of each band:
--
--   bloody_shock_wave    45.5 -> 34.0   -25.3%   asked -25%
--   mass_ice_strike      25.5 -> 29.0   +13.7%   asked +15%
--   triple_energy_bolt   21.0 -> 10.5   -50.0%   asked -50%
--   energy_strike        15.5 -> 17.5   +12.9%   asked +15%
--
-- Nearest-integer would land the two rises closer (+15.7% and +16.1%) and is NOT chosen: consistency
-- with the six bands 0090 already cut by the outward rule is worth more than a third of a point on a
-- 29-point band, which is well inside the spread of a single roll. Deliberate, and recorded so the next
-- person does not "fix" it into a third rounding rule.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. BLOODY SHOCK WAVE: BOTH BANDS, AND WHY IT WAS ON TOP.
--
-- BOTH ITS DAMAGE OUTCOMES CARRY THE SAME BAND and both are cut, or the two halves of one spell
-- disagree. The whole set is damage - there is no third outcome:
--
--   o1  kind 1  target 5 (line_caster_to_target)  radius 0   34-57   grants_experience 0
--   o2  kind 1  target 3 (area around the aim)    radius 1   34-57   grants_experience 1
--
-- It reached 152 at 200 MAG on a target standing on the aim tile because BOTH outcomes land at the full
-- band on a target the corridor passes through. Its application count is 2, so 0090's cap of 3 never
-- touched it, and it was the only top-circle spell not cut anywhere this session. It now lands at 114,
-- behind Blizzard and Mass Fire Strike.
--
-- THE LESSON A FUTURE TUNER NEEDS, measured three times this session: A SPELL'S DAMAGE IS DECIDED BY HOW
-- MANY OUTCOMES IT IS WRITTEN AS, NOT BY ITS BAND. Bloody Shock Wave is two rows and was never cut;
-- Energy Strike is one row capped from eight applications to three and has now been cut and restored.
-- Reading a band and concluding a spell is balanced is the mistake this paragraph exists to prevent.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. TRIPLE ENERGY BOLT AND ENERGY STRIKE.
--
-- TRIPLE ENERGY BOLT is the same trap as Bloody Shock Wave and both outcomes are cut:
--
--   o1  kind 1  target 1 (the target itself)      radius 0  1 strike    16-26  grants_experience 1
--   o2  kind 1  target 3 (area around the aim)    radius 1  3 strikes   16-26  grants_experience 0
--
-- Four applications (1 direct + 3 strikes), so 0090's cap already trimmed it 93 -> 70 before this cut.
-- After the halving it lands at 35, between Chill Wind (39) and Fire Strike (30).
--
-- ENERGY STRIKE is changed for the SECOND time in two files - 0090 cut it 22-39 -> 11-20 and this file
-- raises it to 12-23 - so, as with Mass Ice Strike, the +15% is against 0090's band and not 0087's.
-- It moves 43 -> 49.
--
-- A 15 PERCENT BAND RISE BUYING ONLY 6 POINTS IS NOT AN ERROR: energy_strike is the spell the 3-hit cap
-- bites hardest on. It is one outcome producing 8 applications and keeping 3, and because its
-- `scatter_radius` and `radius` are BOTH 1 every strike's box covers the whole 3x3 - so a centred target
-- is reached by all eight and the three the cap keeps are almost always splash at 50 percent. The band
-- is working on the least efficient part of the spell. Stated as fact, not as a recommendation; the
-- user has not asked for a geometry change here (see section 11).
--
-- ---------------------------------------------------------------------------------------------------
-- 10. CANCELLATION GOES FROM 4 TO 3, BECAUSE ITS 4 STOPPED MEANING ANYTHING.
--
-- The one change in this file the user did not ask for, and the reasoning is entirely about a value
-- 0090 created that has since died.
--
-- 0090 seeded `max_hits_per_target_total` 4 on cancellation as a deliberate exception: it is four
-- `remove_status` outcomes (status ids 2, 3, 4, 5) with no damage outcome at all, and a literal 3 would
-- have left the fourth ward standing after a spell whose description promises to strip them all. That
-- was correct against the resolver as it stood. It is obsolete against the resolver as it now is: the
-- server agent has landed the fix that stops non-damage outcomes spending the hit budget, so all four
-- removals fire under any cap, and the 4 is a dead value a later reader must reconstruct an obsolete
-- resolver to understand.
--
-- 0090 IS NOT EDITED TO SAY 3 - migrations are append-only and it may already be applied somewhere - so
-- the exception is created in one file and retired in the next, which is also the honest record of what
-- was true when.
--
-- MASS LIGHTNING ARROW'S 5 IS LEFT EXACTLY AS 0090 SET IT. It is a DAMAGE spell, its five strikes are
-- five damage applications, and the budget still binds on it; the server fix does not touch it.
--
-- THE SAME FIX ALSO CLOSES 0090's OTHER OPEN FINDING: Mass Ice Strike's chill and Mass Fire Strike's
-- burn now fire under the cap, so the descriptions promising them are true again. Nothing to seed - the
-- localization rows were never changed - but 0090's header still carries it as live, and this is the
-- file that closes it out.
--
-- ---------------------------------------------------------------------------------------------------
-- 11. FIVE OTHER ROWS HAVE MASS ICE STRIKE'S SHAPE. NONE OF THEM ARE TOUCHED HERE.
--
-- `radius >= scatter_radius` on a multi-strike damage outcome is the shape that makes the scatter
-- meaningless: every strike covers the whole box, so every strike reaches everyone in it and the volley
-- is a guaranteed N hits rather than a scattered N. Surveyed across all 26 damage rows:
--
--   energy_strike         o1   8 strikes  radius 1  scatter 1     9/9 tiles - every strike guaranteed
--   lightning_strike      o1   6 strikes  radius 1  scatter 1     9/9
--   mass_magic_missile    o1   8 strikes  radius 1  scatter 1     9/9
--   mass_fire_strike      o2   3 strikes  radius 1  scatter 1     9/9
--   triple_energy_bolt    o2   3 strikes  radius 1  scatter 1     9/9
--   mass_lightning_arrow  o1   5 strikes  radius 1  scatter 0     guaranteed by scatter 0; the radius
--                                                                 is the authored 3x3 spread the user
--                                                                 asked for and is NOT this shape
--
-- The user is tuning spell by spell and has ruled on the two ice spells only, so these are REPORTED and
-- left exactly as they are - two of them (energy_strike, triple_energy_bolt) have their BANDS moved by
-- this file at the user's instruction, which is not the same thing and does not license changing their
-- geometry as well. The 3-hit cap blunts all five, so none is urgent.
--
-- Re-runnable: every statement writes an absolute value and derives nothing from what is already there.

-- --- 1. Mass Ice Strike: the damage outcome covers one tile per strike, not nine --------------------
-- kind = 1 so the chill row sharing the set (section 2) is untouched, matching 0090's rule that a
-- change aimed at damage keys on the kind and never on the ordinal.
UPDATE spell_outcomes
SET radius = 0
WHERE kind = 1
	AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_ice_strike');

-- --- 2. Mass Ice Strike: +15% on 0090's band, NOT on 0087's (section 5) -----------------------------
UPDATE spell_outcomes
SET magnitude_min = 20, magnitude_max = 38
WHERE kind = 1
	AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_ice_strike');

-- --- 3. Bloody Shock Wave: -25%, both damage outcomes (section 8) -----------------------------------
UPDATE spell_outcomes
SET magnitude_min = 25, magnitude_max = 43
WHERE kind = 1
	AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'bloody_shock_wave');

-- --- 4. Triple Energy Bolt: -50%, both damage outcomes (section 9) ----------------------------------
UPDATE spell_outcomes
SET magnitude_min = 8, magnitude_max = 13
WHERE kind = 1
	AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'triple_energy_bolt');

-- --- 5. Energy Strike: +15% on 0090's band, NOT on 0087's (section 9) -------------------------------
UPDATE spell_outcomes
SET magnitude_min = 12, magnitude_max = 23
WHERE kind = 1
	AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'energy_strike');

-- --- 6. Cancellation rejoins the uniform cap of 3 (section 10) --------------------------------------
UPDATE spells
SET max_hits_per_target_total = 3
WHERE spell_name = 'cancellation';
