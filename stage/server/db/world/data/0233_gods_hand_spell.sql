-- release: 0.4.5-alpha
-- content sha256: 819bfe316768ffa3555bca3720ab1493141883ead653d731427ff65b7acef6b4
-- dev-62-wings: God's Hand, a circle 9 magic spell (spell 66) that sends a ray of up to 13 tiles from the caster and ends in a
--   3x3 impact on the aimed tile. It is built from Earth Shock Wave's columns (spell 41, set 47, outcomes 189-191): the same
--   line spell shape (target_kind 2, area_shape 4, behaviour 1), area 1x1, line width 1, wand required, 1280 ms wind-up, and the
--   same INT scaling on the damage rolls (scale_stat 5, 0.33333 per point). What differs: circle 9, required_int 200, mana 190,
--   element 6 (magic, aspect 6), range 9 (area_radius_tiles, as spell 41), line_start_tiles 1 with line_length_tiles 13, 60 ms
--   per tile (beat_step_ms), no cooldown, can_target_self 0, and caps of 1 per strike and 1 in total (spell 41 allows 3).
-- Two outcomes, both damage (kind 1) at 100%, in set 72 (`gods_hand`):
--   o243 (target 7, ray_band): each line tile takes the full roll 30-50 and its two side tiles take 50% splash (radius 1,
--     splash_damage_pct 50); it draws a beat per direct line tile (emits_beats 3, as outcome 189).
--   o244 (target 8, ray_impact): a radius-1 square (3x3) on the aimed tile, the centre takes the full roll 50-80 and the ring
--     50% splash, landing as one beat at the end of the ray (emits_beats 2, as outcome 191).
-- Both pay experience (grants_experience 1, as every damage row of a spell). The spell is obtained through GM /learnspell only:
--   learnable 1, buyable 0, learn_cost 0, and no spell shop, scroll or drop row refers to it.
-- New magic values (wiki): spell_outcomes.target 7 = ray_band, 8 = ray_impact (both new in src/shared/game/spell.h, server).
-- Ids measured free on 2026-12-08: spells 1..65, outcome sets 1..71, outcomes 1..242. Collision guard: a plain INSERT of rows
--   whose key + identity is not already present; another row on one of our ids is NOT overwritten (the duplicate-key error
--   stops the boot). The aspect and the localization rows upsert by their key.

INSERT INTO `spell_outcome_sets` (`id`, `internal_name`)
SELECT `id`, `internal_name` FROM (VALUES
		ROW(72, 'gods_hand')
) AS `new` (`id`, `internal_name`)
WHERE NOT EXISTS (SELECT 1 FROM `spell_outcome_sets` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`internal_name` <=> `new`.`internal_name`);

INSERT INTO `spells` (`id`, `spell_name`, `display_id`, `outcome_set_id`, `behaviour`, `target_kind`, `area_shape`, `element`, `category`, `required_int`, `required_level`, `required_spirit`, `required_item_id`, `mana_cost`, `circle`, `learnable`, `buyable`, `learn_cost`, `cast_ms`, `cooldown_ms`, `duration_ms`, `area_radius_tiles`, `area_x_tiles`, `area_y_tiles`, `line_start_tiles`, `line_length_tiles`, `line_width_tiles`, `tick_count`, `tick_interval_ms`, `hits_per_tick`, `max_hits_per_target_per_tick`, `max_hits_per_target_total`, `max_hits_per_target_per_strike`, `beat_step_ms`, `impact_lead_ms`, `retarget_each_tick`, `can_target_self`, `can_target_friendly`, `can_target_enemy`, `requires_wand`, `castable_in_no_damage_zone`)
SELECT `id`, `spell_name`, `display_id`, `outcome_set_id`, `behaviour`, `target_kind`, `area_shape`, `element`, `category`, `required_int`, `required_level`, `required_spirit`, `required_item_id`, `mana_cost`, `circle`, `learnable`, `buyable`, `learn_cost`, `cast_ms`, `cooldown_ms`, `duration_ms`, `area_radius_tiles`, `area_x_tiles`, `area_y_tiles`, `line_start_tiles`, `line_length_tiles`, `line_width_tiles`, `tick_count`, `tick_interval_ms`, `hits_per_tick`, `max_hits_per_target_per_tick`, `max_hits_per_target_total`, `max_hits_per_target_per_strike`, `beat_step_ms`, `impact_lead_ms`, `retarget_each_tick`, `can_target_self`, `can_target_friendly`, `can_target_enemy`, `requires_wand`, `castable_in_no_damage_zone` FROM (VALUES
		ROW(66, 'gods_hand', 'gods_hand', 72, 1, 2, 4, 6, 1, 200, 0, 0, NULL, 190, 9, 1, 0, 0, 1280, 0, 0, 9, 1, 1, 1, 13, 1, 1, 0, 1, 0, 1, 1, 60, 0, 1, 0, 1, 1, 1, 0)
) AS `new` (`id`, `spell_name`, `display_id`, `outcome_set_id`, `behaviour`, `target_kind`, `area_shape`, `element`, `category`, `required_int`, `required_level`, `required_spirit`, `required_item_id`, `mana_cost`, `circle`, `learnable`, `buyable`, `learn_cost`, `cast_ms`, `cooldown_ms`, `duration_ms`, `area_radius_tiles`, `area_x_tiles`, `area_y_tiles`, `line_start_tiles`, `line_length_tiles`, `line_width_tiles`, `tick_count`, `tick_interval_ms`, `hits_per_tick`, `max_hits_per_target_per_tick`, `max_hits_per_target_total`, `max_hits_per_target_per_strike`, `beat_step_ms`, `impact_lead_ms`, `retarget_each_tick`, `can_target_self`, `can_target_friendly`, `can_target_enemy`, `requires_wand`, `castable_in_no_damage_zone`)
WHERE NOT EXISTS (SELECT 1 FROM `spells` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`spell_name` <=> `new`.`spell_name`);

INSERT INTO `spell_aspects` (`spell_id`, `aspect_id`) VALUES
	(66, 6)
AS new ON DUPLICATE KEY UPDATE `spell_id` = new.`spell_id`, `aspect_id` = new.`aspect_id`;

INSERT INTO `spell_outcomes` (`id`, `set_id`, `ordinal`, `kind`, `target`, `radius`, `chance_pct`, `roll_group`, `roll_weight`, `magnitude_min`, `magnitude_max`, `magnitude_bonus`, `scale_stat`, `scale_floor`, `scale_percent_per`, `duration_ms`, `tick_ms`, `item_id`, `status_effect_id`, `creature_id`, `quantity`, `grants_experience`, `pool`, `emits_beats`, `strike_count`, `scatter_radius`, `strike_step_ms`, `splash_damage_pct`, `field_shape`, `field_width`, `field_height`, `field_group`, `field_outcome_set_id`, `required_skill_level`)
SELECT `id`, `set_id`, `ordinal`, `kind`, `target`, `radius`, `chance_pct`, `roll_group`, `roll_weight`, `magnitude_min`, `magnitude_max`, `magnitude_bonus`, `scale_stat`, `scale_floor`, `scale_percent_per`, `duration_ms`, `tick_ms`, `item_id`, `status_effect_id`, `creature_id`, `quantity`, `grants_experience`, `pool`, `emits_beats`, `strike_count`, `scatter_radius`, `strike_step_ms`, `splash_damage_pct`, `field_shape`, `field_width`, `field_height`, `field_group`, `field_outcome_set_id`, `required_skill_level` FROM (VALUES
		ROW(243, 72, 1, 1, 7, 1, 100, 0, 1, 30, 50, 0, 5, 0, 0.33333e0, 0, 0, NULL, NULL, NULL, 1, 1, 0, 3, 1, 0, 0, 50, 0, 0, 0, 0, NULL, 0),
		ROW(244, 72, 2, 1, 8, 1, 100, 0, 1, 50, 80, 0, 5, 0, 0.33333e0, 0, 0, NULL, NULL, NULL, 1, 1, 0, 2, 1, 0, 0, 50, 0, 0, 0, 0, NULL, 0)
) AS `new` (`id`, `set_id`, `ordinal`, `kind`, `target`, `radius`, `chance_pct`, `roll_group`, `roll_weight`, `magnitude_min`, `magnitude_max`, `magnitude_bonus`, `scale_stat`, `scale_floor`, `scale_percent_per`, `duration_ms`, `tick_ms`, `item_id`, `status_effect_id`, `creature_id`, `quantity`, `grants_experience`, `pool`, `emits_beats`, `strike_count`, `scatter_radius`, `strike_step_ms`, `splash_damage_pct`, `field_shape`, `field_width`, `field_height`, `field_group`, `field_outcome_set_id`, `required_skill_level`)
WHERE NOT EXISTS (SELECT 1 FROM `spell_outcomes` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`set_id` <=> `new`.`set_id` AND `o`.`ordinal` <=> `new`.`ordinal`);

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('spell.gods_hand.name', 'enUS', 'God''s Hand'),
	('spell.gods_hand.description', 'enUS', 'Sends a ray of divine force down a long line for {damage_min} to {damage_max} damage, half as much either side of it, and ends in a heavy blow on the aimed ground.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
