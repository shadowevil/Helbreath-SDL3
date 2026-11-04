-- release: 0.4.5-alpha
-- HB-0856..0863: the 1999 special items. Eighteen weapons and armour pieces join the item table, with the effect rows
--   that carry their abilities (special_items_contracts.md S.5): Xelima x3 (half-health strike), Sword of Medusa
--   (paralyze on hit), Sword of Ice Elemental (chill on hit), Blood x3 (max HP cut), Kloness x3 (plain weapons, HB-0859 is
--   not built), Storm Bringer (4-tile reach), Dark Executor and Lighting Blade (night / day damage), Demon Slayer (+20%
--   vs demons), Excaliber, Merien Shield (untouchable) and Merien Plate Mail (breaks an attacker's weapon, 45 body
--   absorb). The demon category (creature 37) and the /abilityready command (id 17) ship with them.
-- Needs the HB-0856 model: items.glow, item_effects.creature_category_id, kinds 34..42, creature_categories and
--   creature_category_members. The schema pass builds them before this file runs; an existing DEV schema needs one boot
--   with --reorder-columns so items.glow sits after color_id.
-- Numbered after the newest baseline (0201) and 0202, so a fresh schema and an existing one end with the same rows. Ids
--   are stated explicitly and were measured free on 2026-11-04: items 287-304, item_effects 216-226, chat command 17.
-- Insert order: categories, members, effects, items, localization, chat command.
-- Merien Shield carries no absorb row: its 1999 absorption is its defence 50 and block 29, as every shield's (Q6).

INSERT INTO `creature_categories` (`id`, `internal_name`) VALUES
	(1, 'demon');

INSERT INTO `creature_category_members` (`category_id`, `creature_id`) VALUES
	(1, 37);

INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `status_effect_id`, `creature_category_id`, `lifetime_seconds`, `value_min`, `value_max`, `cooldown_ms`) VALUES
	(216, 'xelima_half_health_strike', 34, 3, NULL, NULL, 60, 0, 0, 1200000),
	(217, 'medusa_paralyze_on_hit', 35, 3, 10, NULL, 60, 10, 10, 1200000),
	(218, 'ice_elemental_chill_on_hit', 35, 3, 1, NULL, 60, 30, 30, 1200000),
	(219, 'merien_break_attacker_weapon', 36, 3, NULL, NULL, 60, 0, 0, 1200000),
	(220, 'merien_untouchable', 37, 3, NULL, NULL, 60, 0, 0, 1200000),
	(221, 'blood_max_hp_penalty', 38, 4, NULL, NULL, NULL, 20, 20, 0),
	(222, 'lighting_blade_day_damage', 39, 4, NULL, NULL, NULL, 4, 4, 0),
	(223, 'dark_executor_night_damage', 40, 4, NULL, NULL, NULL, 4, 4, 0),
	(224, 'demon_slayer_demon_damage', 41, 4, NULL, 1, NULL, 20, 20, 0),
	(225, 'storm_bringer_reach', 42, 4, NULL, NULL, NULL, 4, 4, 0),
	(226, 'merien_plate_body_absorb', 33, 4, NULL, NULL, NULL, 45, 45, 0);

INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `glow`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `affix_store_id`, `max_durability`, `damage_dice`, `damage_min`, `damage_max`, `defense`, `block_chance`, `mastery_id`, `sex_restriction`, `faction_restriction`, `required_str`, `required_int`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`) VALUES
	(287, 'xelima_blade', 195, 0, 0, 1, 9, 1, 1, 14, 0, 1, 1, 216, 0, NULL, 8000, 2, 4, 24, 0, 0, 2, 0, 0, 143, 0, 0, 0, 0, 31000, 1),
	(288, 'xelima_axe', 196, 0, 0, 1, 9, 1, 1, 28, 0, 1, 1, 216, 0, NULL, 5000, 3, 4, 25, 0, 0, 4, 0, 0, 169, 0, 0, 0, 0, 31000, 1),
	(289, 'xelima_rapier', 197, 0, 0, 1, 8, 1, 1, 29, 0, 1, 1, 216, 0, NULL, 5000, 2, 3, 13, 0, 0, 3, 0, 0, 39, 0, 0, 0, 0, 25000, 1),
	(290, 'sword_of_medusa', 198, 0, 0, 2, 9, 1, 1, 14, 0, 1, 1, 217, 0, NULL, 7000, 2, 4, 24, 0, 0, 2, 0, 0, 130, 0, 0, 0, 0, 31000, 1),
	(291, 'sword_of_ice_elemental', 199, 0, 0, 3, 9, 1, 1, 14, 0, 1, 1, 218, 0, NULL, 7000, 2, 4, 24, 0, 0, 2, 0, 0, 130, 0, 0, 0, 0, 31000, 1),
	(292, 'blood_sword', 9, 0, 20, 0, 9, 1, 1, 14, 0, 1, 1, 221, 0, NULL, 8000, 4, 5, 29, 0, 0, 2, 0, 0, 143, 0, 0, 0, 0, 31000, 1),
	(293, 'blood_axe', 17, 0, 20, 0, 8, 1, 1, 15, 0, 1, 1, 221, 0, NULL, 5000, 3, 5, 20, 0, 0, 4, 0, 0, 104, 0, 0, 0, 0, 25000, 1),
	(294, 'blood_rapier', 8, 0, 20, 0, 8, 1, 1, 29, 0, 1, 1, 221, 0, NULL, 5000, 2, 4, 12, 0, 0, 3, 0, 0, 39, 0, 0, 0, 0, 25000, 1),
	(295, 'kloness_blade', 278, 0, 0, 0, 9, 1, 1, 14, 0, 1, 1, 0, 0, NULL, 8000, 2, 4, 26, 0, 0, 2, 0, 0, 156, 0, 0, 0, 0, 12000, 1),
	(296, 'kloness_axe', 279, 0, 0, 0, 9, 1, 1, 28, 0, 1, 1, 0, 0, NULL, 5000, 3, 4, 28, 0, 0, 4, 0, 0, 182, 0, 0, 0, 0, 8000, 1),
	(297, 'kloness_esterk', 280, 0, 0, 0, 8, 1, 1, 29, 0, 1, 1, 0, 0, NULL, 5000, 2, 4, 14, 0, 0, 3, 0, 0, 65, 0, 0, 0, 0, 6000, 1),
	(298, 'storm_bringer', 274, 0, 0, 0, 9, 1, 1, 14, 0, 1, 1, 225, 0, NULL, 3000, 3, 3, 30, 0, 0, 2, 0, 0, 143, 65, 0, 0, 0, 12000, 1),
	(299, 'dark_executor', 276, 0, 0, 0, 9, 1, 1, 14, 0, 1, 1, 223, 0, NULL, 4000, 2, 5, 27, 0, 0, 2, 0, 0, 169, 0, 0, 0, 0, 14000, 1),
	(300, 'lighting_blade', 277, 0, 0, 0, 9, 1, 1, 14, 0, 1, 1, 222, 0, NULL, 4000, 2, 5, 27, 0, 0, 2, 0, 0, 169, 0, 0, 0, 0, 14000, 1),
	(301, 'demon_slayer', 201, 0, 20, 0, 9, 1, 1, 14, 0, 1, 1, 224, 0, NULL, 5000, 4, 6, 30, 0, 0, 2, 0, 0, 156, 0, 0, 0, 0, 25000, 1),
	(302, 'excaliber', 4, 0, 0, 0, 8, 1, 1, 14, 0, 1, 1, 0, 0, NULL, 8000, 2, 6, 24, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 31000, 1),
	(303, 'merien_shield', 204, 0, 0, 2, 7, 1, 2, 2, 0, 1, 1, 220, 0, NULL, 1600, 1, 0, 0, 50, 29, 9, 0, 0, 40, 0, 0, 0, 0, 45000, 1),
	(304, 'merien_plate_mail', 149, 0, 11, 2, 2, 1, 2, 19, 0, 1, 1, 226, 219, NULL, 5000, 1, 0, 0, 60, 0, -1, 0, 0, 100, 0, 0, 0, 0, 45000, 1);

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.xelima_blade.name', 'enUS', 'Xelima Blade'),
	('item.xelima_axe.name', 'enUS', 'Xelima Axe'),
	('item.xelima_rapier.name', 'enUS', 'Xelima Rapier'),
	('item.sword_of_medusa.name', 'enUS', 'Sword of Medusa'),
	('item.sword_of_ice_elemental.name', 'enUS', 'Sword of Ice Elemental'),
	('item.blood_sword.name', 'enUS', 'Blood Sword'),
	('item.blood_axe.name', 'enUS', 'Blood Axe'),
	('item.blood_rapier.name', 'enUS', 'Blood Rapier'),
	('item.kloness_blade.name', 'enUS', 'Kloness Blade'),
	('item.kloness_axe.name', 'enUS', 'Kloness Axe'),
	('item.kloness_esterk.name', 'enUS', 'Kloness Esterk'),
	('item.storm_bringer.name', 'enUS', 'Storm Bringer'),
	('item.dark_executor.name', 'enUS', 'Dark Executor'),
	('item.lighting_blade.name', 'enUS', 'Lighting Blade'),
	('item.demon_slayer.name', 'enUS', 'Demon Slayer'),
	('item.excaliber.name', 'enUS', 'Excaliber'),
	('item.merien_shield.name', 'enUS', 'Merien Shield'),
	('item.merien_plate_mail.name', 'enUS', 'Merien Plate Mail'),
	('item.xelima_blade.description', 'enUS', 'A blade that glows red, forged for ending a fight in one blow.'),
	('item.xelima_axe.description', 'enUS', 'An axe that glows red, forged for ending a fight in one blow.'),
	('item.xelima_rapier.description', 'enUS', 'A rapier that glows red, forged for ending a fight in one blow.'),
	('item.sword_of_medusa.description', 'enUS', 'A sword that glows green, its edge cold as stone.'),
	('item.sword_of_ice_elemental.description', 'enUS', 'A sword that glows blue, its edge cold as ice.'),
	('item.blood_sword.description', 'enUS', 'A sword steeped in blood. It hits hard and drinks the wielder''s vitality.'),
	('item.blood_axe.description', 'enUS', 'An axe steeped in blood. It hits hard and drinks the wielder''s vitality.'),
	('item.blood_rapier.description', 'enUS', 'A rapier steeped in blood. It hits hard and drinks the wielder''s vitality.'),
	('item.kloness_blade.description', 'enUS', 'A blade of Kloness make.'),
	('item.kloness_axe.description', 'enUS', 'An axe of Kloness make.'),
	('item.kloness_esterk.description', 'enUS', 'An esterk of Kloness make.'),
	('item.storm_bringer.description', 'enUS', 'A blade that calls a tornado with every swing, striking from afar.'),
	('item.dark_executor.description', 'enUS', 'A blade that grows deadlier in the dark.'),
	('item.lighting_blade.description', 'enUS', 'A blade that grows deadlier in the light.'),
	('item.demon_slayer.description', 'enUS', 'A blade blessed against the creatures of the abyss.'),
	('item.excaliber.description', 'enUS', 'A legendary sword, light in the hand and keen as new steel.'),
	('item.merien_shield.description', 'enUS', 'A shield of the Merien order that glows with a protective light.'),
	('item.merien_plate_mail.description', 'enUS', 'Plate armour of the Merien order that glows with a protective light.'),
	('effect.ability_half_health_strike.description', 'enUS', 'For {seconds} seconds, each blow against a player deals at least half of their remaining health.'),
	('effect.ability_status_on_hit.description', 'enUS', 'For {seconds} seconds, each blow against a player inflicts {status} for {value_min} seconds.'),
	('effect.ability_break_attacker_weapon.description', 'enUS', 'For {seconds} seconds, a player who strikes you breaks the weapon they strike with.'),
	('effect.ability_untouchable.description', 'enUS', 'For {seconds} seconds, players cannot harm you.'),
	('effect.max_hp_penalty_percent.description', 'enUS', 'Reduces maximum health by {value_min}%, and health regeneration with it.'),
	('effect.damage_bonus_by_day.description', 'enUS', 'Adds {value_min} damage by day.'),
	('effect.damage_bonus_at_night.description', 'enUS', 'Adds {value_min} damage at night.'),
	('effect.damage_percent_vs_category.description', 'enUS', 'Deals {value_min}% more damage to {category}.'),
	('effect.melee_reach_tiles.description', 'enUS', 'Strikes from up to {value_min} tiles away.'),
	('creature_category.demon.name', 'enUS', 'Demons'),
	('chatcmd.ability_ready.desc', 'enUS', 'Make a special ability ready at once: its cooldown ends. --player names someone else.'),
	('chatcmd.ability_ready.param.player', 'enUS', 'player'),
	('chatcmd.ability_ready.param.player.desc', 'enUS', 'The player whose ability to ready; leave it out for yourself.'),
	('chatcmd.ability_ready.done', 'enUS', 'Special ability ready.'),
	('chatcmd.ability_ready.none', 'enUS', 'No item with a special ability is worn.'),
	('chatcmd.ability_ready.fail.player', 'enUS', '{0} is not in the world.');

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(17, 'abilityready', 50, 'chatcmd.ability_ready.desc', 1);

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `is_value_optional`, `is_flag_only`, `role_level`, `name_key`, `description_key`) VALUES
	(17, 0, 5, 1, 0, 0, 50, 'chatcmd.ability_ready.param.player', 'chatcmd.ability_ready.param.player.desc');
