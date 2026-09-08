-- release: 0.1.1-alpha
-- world.db schema v87: THE DAMAGE, HEAL AND RESTORE BANDS, RE-AUTHORED BY HAND. The second half of the
-- catalogue re-author (0086 was the INT ladder). Four things move on every payload row of the 25 spells
-- that carry one: the band, the bonus, the scaling rate, and - for the four restorative spells - which
-- stat scales it at all.
--
-- WHY. User, 2026-09-07 (relayed by the PM): the same re-author that produced 0086. The user wrote a
-- band for every spell and reviewed a per-target table of what those bands do before saying
-- *"Lets make the changes, and we can tweak after."*
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE BAND IS PER-STRIKE, WHICH IS THE LITERAL MEANING OF THE TWO COLUMNS.
--
-- `magnitude_min` / `magnitude_max` are ONE APPLICATION. So a spell whose outcome set throws four things
-- gets its band written onto all four rows, not divided between them - Mass Fire Strike's aimed hit and
-- each of its three scattered strikes are all 28-55, and Blizzard's corridor, its area and its aimed
-- tile are all 55-85. This was the reading put to the user with a table of the resulting per-target
-- totals beside it, and it is the reading they approved.
--
-- IT IS ALSO WHY THE LADDER NOW INVERTS, and that is recorded rather than corrected. Mass Ice Strike
-- (circle 7) throws 33 strikes into a 5x5 and every one of them can reach a victim on the centre tile,
-- so it expects ~561 damage at MAG 200 against Blizzard's ~321 (circle 9) and Meteor Strike's ~101
-- (circle 8). NOTHING IN THIS FILE TRIES TO FIX THAT by shaving a band the user authored: the inversion
-- is a property of `strike_count`, which the user's table does not address, and the honest move is to
-- ship their numbers and report the ladder. The full table is in the SQL agent's report.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. `magnitude_bonus` GOES TO 0 EVERYWHERE, AND THE ARITHMETIC FORCES IT.
--
-- The user described every band as "band + MAG bonus", i.e. the MAG scaling IS the bonus and there is no
-- separate guaranteed floor on top. That reading is not merely consistent with their anchors, it is the
-- ONLY thing consistent with them. They gave Energy Strike twice: 12-30 at base and 20-50 at 200 MAG.
-- The resolver computes `roll * (1 + MAG * pct/100) + bonus` (world_runtime.cpp roll_outcome_magnitude),
-- so those two anchors are two equations:
--
--     12 * f + bonus = 20          30 * f + bonus = 50
--
-- Subtracting: 18f = 30, so f = 1.66667 and bonus = 20 - 12 * 1.66667 = 0. There is no other solution.
-- A non-zero bonus cannot satisfy both anchors at once.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. `scale_percent_per` GOES TO 0.33333 EVERYWHERE, FROM THE SAME TWO ANCHORS.
--
-- f = 1.66667 at MAG 200 with `scale_floor` 0 means (f - 1) * 100 / 200 = 0.33333 percent of the roll
-- per point of MAG. It replaces the uniform 0.30303 that 0055 seeded to reproduce the 1999 MAG/3.3
-- constant exactly - a remake number replacing a ported one, which is the whole point of the re-author.
-- At MAG 200 the multiplier moves from 1.606 to 1.667: about 4% more, on top of bands that changed far
-- more than that. `scale_floor` stays 0; no spell in the catalogue has ever used it.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. HEALS AND STAMINA RESTORES START SCALING, ON SPIRIT.
--
-- All four restorative rows carry `scale_stat` 0 today, which means they do not scale at all: a 200-SPI
-- cleric heals for exactly what a warrior holding a wand heals for. They take `scale_stat` 6 (spirit),
-- so SPI is finally the potency stat for restoration the way MAG is for damage.
--
-- THIS CHANGES ALMOST NOTHING TODAY AND THAT IS WORTH SAYING PLAINLY. The highest SPIRIT on any live
-- character is 11; every other character has 10. At SPI 10 the multiplier is 1.033, so the scaling is
-- worth 3% and the four spells are, in practice, their bare bands. Combined with the bonus going to 0
-- (section 2), every restorative spell gets WEAKER at today's stat spreads:
--
--     heal                    12-22  ->   4-12       (band 2-12 + bonus 10  ->  band 4-12 + bonus 0)
--     great_heal              24-60  ->  12-32
--     stamina_recovery        12-40  ->   8-18
--     great_stamina_recovery  20-80  ->  18-32
--
-- Those are the user's own authored bands, so the nerf is intended content and not a side effect - but
-- it is a large one, it lands the moment this file applies, and the SPIRIT scaling that is meant to earn
-- it back does not exist for anyone yet.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. WHAT IS DELIBERATELY NOT HERE.
--
--   the poison bands   Poison and Mass Poison carry their potency on an `apply_status` row, not a damage
--                      row, and it needs a tick rate and a duration to mean anything. 0088.
--   strike_count       Untouched. Section 1 explains why the inversion is left standing.
--   splash_damage_pct  Untouched. Ice Strike's 21 strikes still carry `radius` 0 and therefore splash
--                      onto nothing, which is why it expects LESS per target than Fire Ball despite a
--                      band twice the size. Reported, not fixed - it is a shape question, not a band.
--
-- 6. RE-RUNNABLE. Every statement sets absolute values and is keyed on a spell name and an outcome kind,
-- so a second application writes the same bytes.

-- ---------------------------------------------------------------------------------------------------
-- 1. THE DAMAGE ROWS. `kind` 1 is damage; the band goes on EVERY damage row the spell owns (section 1),
-- which is why these are keyed on the set and the kind rather than on an ordinal.

UPDATE spell_outcomes SET magnitude_min =  4, magnitude_max = 10, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'magic_missile');

UPDATE spell_outcomes SET magnitude_min =  6, magnitude_max = 14, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'energy_bolt');

UPDATE spell_outcomes SET magnitude_min =  8, magnitude_max = 19, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'fire_ball');

UPDATE spell_outcomes SET magnitude_min = 12, magnitude_max = 24, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'fire_strike');

UPDATE spell_outcomes SET magnitude_min = 16, magnitude_max = 32, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_arrow');

UPDATE spell_outcomes SET magnitude_min = 12, magnitude_max = 21, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'tremor');

UPDATE spell_outcomes SET magnitude_min = 26, magnitude_max = 44, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning');

UPDATE spell_outcomes SET magnitude_min = 18, magnitude_max = 29, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'chill_wind');

-- Both bolts, the aimed one and the three scattered ones, are 16-26 each. Section 1.
UPDATE spell_outcomes SET magnitude_min = 16, magnitude_max = 26, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'triple_energy_bolt');

UPDATE spell_outcomes SET magnitude_min = 28, magnitude_max = 46, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_bolt');

UPDATE spell_outcomes SET magnitude_min = 18, magnitude_max = 36, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_lightning_arrow');

UPDATE spell_outcomes SET magnitude_min = 21, magnitude_max = 44, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'ice_strike');

UPDATE spell_outcomes SET magnitude_min = 22, magnitude_max = 39, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'energy_strike');

UPDATE spell_outcomes SET magnitude_min = 28, magnitude_max = 55, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_fire_strike');

UPDATE spell_outcomes SET magnitude_min = 29, magnitude_max = 51, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_chill_wind');

-- The corridor and the aimed tile are both 34-57, so the wave no longer breaks harder at the far end -
-- the description that said it did is corrected in 0089.
UPDATE spell_outcomes SET magnitude_min = 34, magnitude_max = 57, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'bloody_shock_wave');

UPDATE spell_outcomes SET magnitude_min = 36, magnitude_max = 66, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_ice_strike');

UPDATE spell_outcomes SET magnitude_min = 37, magnitude_max = 70, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_strike');

UPDATE spell_outcomes SET magnitude_min = 44, magnitude_max = 77, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'meteor_strike');

UPDATE spell_outcomes SET magnitude_min = 45, magnitude_max = 80, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_magic_missile');

-- Blizzard owns THREE damage rows - the corridor, the area and the aimed tile - and all three take the
-- band. The aimed tile was 5-5 + bonus 20, a shape that only made sense as a 1999 port; it is now a full
-- 55-85 like the other two.
UPDATE spell_outcomes SET magnitude_min = 55, magnitude_max = 85, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 1 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'blizzard');

-- ---------------------------------------------------------------------------------------------------
-- 2. THE RESTORATIVE ROWS. `kind` 2 is heal, `kind` 3 is restore_pool; both take `scale_stat` 6 (spirit)
-- rather than 0. Section 4 - and section 4 is also where the size of the nerf is recorded.

UPDATE spell_outcomes SET magnitude_min =  4, magnitude_max = 12, magnitude_bonus = 0,
	scale_stat = 6, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 2 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'heal');

UPDATE spell_outcomes SET magnitude_min = 12, magnitude_max = 32, magnitude_bonus = 0,
	scale_stat = 6, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 2 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'great_heal');

UPDATE spell_outcomes SET magnitude_min =  8, magnitude_max = 18, magnitude_bonus = 0,
	scale_stat = 6, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 3 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'stamina_recovery');

UPDATE spell_outcomes SET magnitude_min = 18, magnitude_max = 32, magnitude_bonus = 0,
	scale_stat = 6, scale_floor = 0, scale_percent_per = 0.33333
	WHERE kind = 3 AND set_id = (SELECT outcome_set_id FROM spells
	                             WHERE spell_name = 'great_stamina_recovery');
