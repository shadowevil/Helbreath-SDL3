-- release: 0.2.0-alpha
-- content sha256: b1bc7a32285a038ebab3482c4aeac9fe7f5d7ca04a2c870e974f725eacea9556
-- content sha256 (name form): bbc6e4a2d8c3c247fd9d92ceb152e8fd3b1500d016a3b5ec32f4b47770e50342
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0411: Teleport, a circle 3 spell that steps the caster through the weave to the tile they point at (outcome kind 16
-- `teleport_to_aim`, spell target 4 `destination`; both new in src/shared/game/spell.h). It is built from Recall's rows
-- (spell 56, set 63, outcome 216): the same direct behaviour, caster-targeted single outcome at 100%, the same aspect and the
-- same 1280 ms wind-up that every spell carries (user rule 2026-10-08: the wind-up is the same for every spell). It keeps
-- Recall's cast range of 13 tiles and its `display_id` `recall` on purpose, so the cast shows Recall's effect until it has
-- its own. What differs: its own outcome set (71) and outcome (242), target_kind 4 (a destination the caster points at, not a
-- ground area), circle 3, mana cost 100, required_int 100, learn cost 1000 (the usual circle 3 price, 700 to 1100), cooldown 5000 ms (user ruling 2026-10-08: a 5 s cooldown). Ids run
-- sets 1..70, outcomes 1..241, spells 1..64 and spell shop rows 1..64 with no reserved range, so these take the next ones.
-- The wizard tower (spell shop 1) sells it after its last spell (sort order 64). The enUS name and description are plain
-- localization rows. The spell is not granted to anyone: a player buys it, or a character_spells row grants it by hand.
INSERT INTO `spell_outcome_sets` (`id`, `internal_name`) VALUES
	(71, 'teleport')
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `internal_name` = new.`internal_name`;

INSERT INTO `spells` (`id`, `spell_name`, `display_id`, `outcome_set_id`, `behaviour`, `target_kind`, `area_shape`, `element`, `category`, `required_int`, `required_level`, `mana_cost`, `circle`, `learnable`, `buyable`, `learn_cost`, `cast_ms`, `cooldown_ms`, `duration_ms`, `cast_range_tiles`, `area_x_tiles`, `area_y_tiles`, `line_start_tiles`, `line_length_tiles`, `line_width_tiles`, `tick_count`, `tick_interval_ms`, `hits_per_tick`, `max_hits_per_target_per_tick`, `max_hits_per_target_total`, `retarget_each_tick`, `can_target_self`, `can_target_friendly`, `can_target_enemy`, `requires_wand`, `beat_step_ms`, `max_hits_per_target_per_strike`, `castable_in_no_damage_zone`, `required_spirit`, `required_item_id`) VALUES
	(65, 'teleport', 'recall', 71, 2, 4, 0, 0, 0, 100, 0, 100, 3, 1, 1, 1000, 1280, 5000, 0, 13, 0, 0, 0, 0, 0, 1, 0, 1, 0, 3, 1, 1, 1, 1, 1, 0, 0, 1, 0, NULL)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `spell_name` = new.`spell_name`, `display_id` = new.`display_id`, `outcome_set_id` = new.`outcome_set_id`, `behaviour` = new.`behaviour`, `target_kind` = new.`target_kind`, `area_shape` = new.`area_shape`, `element` = new.`element`, `category` = new.`category`, `required_int` = new.`required_int`, `required_level` = new.`required_level`, `mana_cost` = new.`mana_cost`, `circle` = new.`circle`, `learnable` = new.`learnable`, `buyable` = new.`buyable`, `learn_cost` = new.`learn_cost`, `cast_ms` = new.`cast_ms`, `cooldown_ms` = new.`cooldown_ms`, `duration_ms` = new.`duration_ms`, `cast_range_tiles` = new.`cast_range_tiles`, `area_x_tiles` = new.`area_x_tiles`, `area_y_tiles` = new.`area_y_tiles`, `line_start_tiles` = new.`line_start_tiles`, `line_length_tiles` = new.`line_length_tiles`, `line_width_tiles` = new.`line_width_tiles`, `tick_count` = new.`tick_count`, `tick_interval_ms` = new.`tick_interval_ms`, `hits_per_tick` = new.`hits_per_tick`, `max_hits_per_target_per_tick` = new.`max_hits_per_target_per_tick`, `max_hits_per_target_total` = new.`max_hits_per_target_total`, `retarget_each_tick` = new.`retarget_each_tick`, `can_target_self` = new.`can_target_self`, `can_target_friendly` = new.`can_target_friendly`, `can_target_enemy` = new.`can_target_enemy`, `requires_wand` = new.`requires_wand`, `beat_step_ms` = new.`beat_step_ms`, `max_hits_per_target_per_strike` = new.`max_hits_per_target_per_strike`, `castable_in_no_damage_zone` = new.`castable_in_no_damage_zone`, `required_spirit` = new.`required_spirit`, `required_item_id` = new.`required_item_id`;

INSERT INTO `spell_aspects` (`spell_id`, `aspect_id`) VALUES
	(65, 6)
AS new ON DUPLICATE KEY UPDATE `spell_id` = new.`spell_id`, `aspect_id` = new.`aspect_id`;

INSERT INTO `spell_outcomes` (`id`, `set_id`, `ordinal`, `kind`, `target`, `radius`, `chance_pct`, `roll_group`, `roll_weight`, `magnitude_min`, `magnitude_max`, `magnitude_bonus`, `scale_stat`, `scale_floor`, `scale_percent_per`, `duration_ms`, `tick_ms`, `item_id`, `status_effect_id`, `creature_id`, `quantity`, `grants_experience`, `pool`, `emits_beats`, `strike_count`, `scatter_radius`, `strike_step_ms`, `splash_damage_pct`, `field_shape`, `field_width`, `field_height`, `field_group`, `field_outcome_set_id`, `required_skill_level`) VALUES
	(242, 71, 1, 16, 0, 0, 100, 0, 1, 0, 0, 0, 0, 0, 0.0e0, 0, 0, NULL, NULL, NULL, 1, 0, 0, 1, 1, 0, 0, 50, 0, 0, 0, 0, NULL, 0)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `set_id` = new.`set_id`, `ordinal` = new.`ordinal`, `kind` = new.`kind`, `target` = new.`target`, `radius` = new.`radius`, `chance_pct` = new.`chance_pct`, `roll_group` = new.`roll_group`, `roll_weight` = new.`roll_weight`, `magnitude_min` = new.`magnitude_min`, `magnitude_max` = new.`magnitude_max`, `magnitude_bonus` = new.`magnitude_bonus`, `scale_stat` = new.`scale_stat`, `scale_floor` = new.`scale_floor`, `scale_percent_per` = new.`scale_percent_per`, `duration_ms` = new.`duration_ms`, `tick_ms` = new.`tick_ms`, `item_id` = new.`item_id`, `status_effect_id` = new.`status_effect_id`, `creature_id` = new.`creature_id`, `quantity` = new.`quantity`, `grants_experience` = new.`grants_experience`, `pool` = new.`pool`, `emits_beats` = new.`emits_beats`, `strike_count` = new.`strike_count`, `scatter_radius` = new.`scatter_radius`, `strike_step_ms` = new.`strike_step_ms`, `splash_damage_pct` = new.`splash_damage_pct`, `field_shape` = new.`field_shape`, `field_width` = new.`field_width`, `field_height` = new.`field_height`, `field_group` = new.`field_group`, `field_outcome_set_id` = new.`field_outcome_set_id`, `required_skill_level` = new.`required_skill_level`;

INSERT INTO `spell_shop_spells` (`id`, `spell_shop_id`, `spell_id`, `sort_order`) VALUES
	(65, 1, 65, 64)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `spell_shop_id` = new.`spell_shop_id`, `spell_id` = new.`spell_id`, `sort_order` = new.`sort_order`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('spell.teleport.description', 'enUS', 'Steps you through the weave to the tile you point at, anywhere you can see - walls do not stop it. The ground there must be open with nobody standing on it; otherwise the mist runs red and the spell waits for another mark.'),
	('spell.teleport.name', 'enUS', 'Teleport')
AS new ON DUPLICATE KEY UPDATE `key` = new.`key`, `locale` = new.`locale`, `text` = new.`text`;
