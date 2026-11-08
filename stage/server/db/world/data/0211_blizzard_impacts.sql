-- release: 0.4.5-alpha
-- HB-0883: Blizzard resolves as impacts (.claude/design/plans/blizzard_impacts.md). Outcome target 6 (`impact_line`)
--   makes the damage row and the freeze row read one per-cast impact list: the corridor steps plus the 4 zone
--   impacts. Behaviour stays ice_linear, so Earth Shock Wave and Bloody Shock Wave are untouched.
-- Set 1 (spell 7): o1 (damage 37-59, radius 1, splash 50%, pays experience) and o2 (chill, 2000 ms, radius 0) only
--   change target, 5 -> 6; the server draws beats from the first target-6 row whose emits_beats is not 0 (o1).
--   o3 (aim 3x3) and o4 (aim tile) retire: the zone is now the 4 impacts, so both rows are deleted rather than
--   left dead. Nothing references an outcome id. `spells` row 7 is unchanged.
-- Each statement is guarded by the row's old target, so a second run changes nothing.

UPDATE `spell_outcomes` SET `target` = 6
	WHERE `id` = 1 AND `set_id` = 1 AND `ordinal` = 1 AND `target` = 5;

UPDATE `spell_outcomes` SET `target` = 6
	WHERE `id` = 2 AND `set_id` = 1 AND `ordinal` = 2 AND `target` = 5;

DELETE FROM `spell_outcomes` WHERE `id` = 3 AND `set_id` = 1 AND `ordinal` = 3 AND `target` = 3;

DELETE FROM `spell_outcomes` WHERE `id` = 4 AND `set_id` = 1 AND `ordinal` = 4 AND `target` = 2;
