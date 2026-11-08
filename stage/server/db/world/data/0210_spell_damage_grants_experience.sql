-- release: 0.4.5-alpha
-- HB-0881: spell damage pays experience. User ruling 2026-11-05: every damage application of a non-field spell
--   pays experience, splash included; world/field spells (fire_wall 35, fire_field 36, poison_cloud 37,
--   spike_field 38, ice_storm 39, cloud_kill 40), whose damage comes through a ground field, pay none.
--   `spell_outcomes.grants_experience` is the authored switch.
-- Supersedes the 1999 rule of legacy migration world/0084 sect. 7 (experience "for the AIMED roll only and never
--   for splash", enforced there by the table's shape: direct row 1, splash row 0). Rows left at 0 by that shape:
--   blizzard 7 (o1, o3), triple_energy_bolt 15 (o125), mass_fire_strike 16 (o127), bloody_shock_wave 26 (o140),
--   earth_shock_wave 41 (o189, o190).
-- Part 1 is keyed through spells.outcome_set_id of spells outside 35-40, and never touches a set that is some
--   outcome's field_outcome_set_id. Part 2 clears the four field-set damage rows that still paid (sets 41, 42, 44, 45).

UPDATE `spell_outcomes` o
	JOIN `spells` s ON s.`outcome_set_id` = o.`set_id`
	LEFT JOIN `spell_outcomes` f ON f.`field_outcome_set_id` = o.`set_id`
	SET o.`grants_experience` = 1
	WHERE o.`kind` = 1 AND o.`grants_experience` = 0
		AND s.`id` NOT IN (35, 36, 37, 38, 39, 40)
		AND f.`id` IS NULL;

UPDATE `spell_outcomes` o
	JOIN (SELECT DISTINCT `field_outcome_set_id` AS set_id FROM `spell_outcomes` WHERE `field_outcome_set_id` IS NOT NULL) p
		ON p.set_id = o.`set_id`
	SET o.`grants_experience` = 0
	WHERE o.`kind` = 1 AND o.`grants_experience` = 1;
