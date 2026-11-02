-- release: 0.4.5-alpha
-- HB-0834: Alchemy, the sixth profession (cooking 2, mining 1, ..., herbalism 5, alchemy 6). Brew potions from herbs and creature parts in
--   an alchemy bowl (an item, never a gameobject). Contract: .claude/design/plans/alchemy_contracts.md sect. B, D and G.
-- Adds: profession 6 (herbalism's numbers); Marta's trainer offering 4114 (she teaches Herbalism too) and her shop row 373 selling the
--   bowl (item 267, shop 1 marta_shop); items 267-286 (the bowl, 12 potions, 7 recipe notes); item_effects 79-98; recipes 18-36 with
--   their inputs and outputs (all profession 6, station 2 alchemy, 3000 ms, 100 percent gain); appearance_colors (6, 37) the berserk
--   orange; the English names. Rows the schema models carry: recipes.learn_mode, item_effects.status_effect_id / recipe_id,
--   maps.difficulty_tier / herb_regrow_players, herbs.min_map_tier.
-- Displays: only the bowl is new (457). Greater potions 268-270 use display 269 with colour 3 / 1 / 2 (health, mana, stamina); small / big
--   rejuvenation use 371 / 372 with violet 30; the wards, berserk, invisibility and unfreeze use 231 with colours 27 / 22 / 23 / 37 / 36 / 28 / 24;
--   the notes share display 31.
-- Berserk orange: appearance_colors (6, 37) is a luminance row (blend_mode 1, like 0094's ids 22-36), RGB 255, 132, 38 = the Berserk
--   spell's overlay colour.
-- Recipes: recipes 18-20 are starters (learn_mode 2), 21-27 / 30 / 31 are found by brewing (3), 28 / 29 / 32-36 are read from notes (4). The notes'
--   item_effects 92-98 (kind 25 learn_recipe) name recipes 28, 29, 32, 33, 34, 35, 36. Unlearning the profession keeps the recipe book
--   (character_recipes is not tied to character_professions).
-- Herb re-rank (plan sect. 5): bloodpoppy / redcurrant_bush / blueberry_bush required_skill 50 -> 100, nightshade 175 -> 250, and their items'
--   value follows the rank price (198, 209, 210: 10 -> 20; 202: 40 -> 80). herbs.min_map_tier is the rank's tier (skill 1, 50 -> 1;
--   100, 175 -> 2; 250 -> 3; 325 -> 4).
-- Map tiers: maps.difficulty_tier 1 easy, 2 medium, 3 hard, 4 very hard on the 15 + 8 + 7 + 7 maps the contract lists (middleland 2 and
--   bloodyisle 3 are overrides); every other map stays 0, unrated. bloodyisle herb_regrow_players = 6.
-- New magic values: professions.id 6 = alchemy; recipes.station_type 2 = alchemy; recipes.learn_mode 1 with_profession, 2 starter,
--   3 discover, 4 note; item_effects.kind 23 rejuvenate, 24 remove_status, 25 learn_recipe, 26 opens_alchemy; items.item_sub_type 40 =
--   recipe note; maps.difficulty_tier 0-4; appearance_colors usage 6 id 37 = berserk orange.
-- Collision guard: the profession, offering, items, recipes and effects are plain INSERTs of rows whose key + identity is not already
--   present; another row on one of our ids is NOT overwritten, the duplicate-key error stops the boot. A re-run finds every row and inserts
--   nothing; the links, colour and names upsert by their key and the UPDATEs touch only rows that differ.
INSERT INTO `appearance_colors` (`usage`, `id`, `blend_mode`, `red`, `green`, `blue`) VALUES
	(6, 37, 1, 255, 132, 38)
AS new ON DUPLICATE KEY UPDATE `blend_mode` = new.`blend_mode`, `red` = new.`red`, `green` = new.`green`, `blue` = new.`blue`;
INSERT INTO `professions` (`id`, `internal_name`, `kind`, `skill_max`, `top_step_cost`, `learn_cost_gold`)
SELECT `id`, `internal_name`, `kind`, `skill_max`, `top_step_cost`, `learn_cost_gold` FROM (VALUES
		ROW(6, 'alchemy', 1, 400, 2500, 1000)
) AS `new` (`id`, `internal_name`, `kind`, `skill_max`, `top_step_cost`, `learn_cost_gold`)
WHERE NOT EXISTS (SELECT 1 FROM `professions` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`internal_name` <=> `new`.`internal_name`);
INSERT INTO `npc_offerings` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order`)
SELECT `id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order` FROM (VALUES
		ROW(4114, 53, 9, NULL, NULL, NULL, 6, 5)
) AS `new` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order`)
WHERE NOT EXISTS (SELECT 1 FROM `npc_offerings` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`creature_id` <=> `new`.`creature_id` AND `o`.`profession_id` <=> `new`.`profession_id`);
INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`)
SELECT `id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable` FROM (VALUES
		ROW(267, 'alchemy_bowl', 457, 0, 0, 0, 1, 8, 0, 0, 6, 0, 1, 91, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
		ROW(268, 'greater_health_potion', 269, 0, 3, 0, 3, 3, 3, 0, NULL, 0, 50, 81, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 150, 1),
		ROW(269, 'greater_mana_potion', 269, 0, 1, 0, 3, 3, 3, 0, NULL, 0, 50, 82, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 150, 1),
		ROW(270, 'greater_stamina_potion', 269, 0, 2, 0, 3, 3, 3, 0, NULL, 0, 50, 83, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 150, 1),
		ROW(271, 'small_rejuvenation_potion', 371, 0, 30, 0, 3, 3, 3, 0, NULL, 0, 50, 79, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 400, 1),
		ROW(272, 'big_rejuvenation_potion', 372, 0, 30, 0, 3, 3, 3, 0, NULL, 0, 50, 80, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 1000, 1),
		ROW(273, 'defense_potion', 231, 0, 27, 0, 3, 3, 3, 0, NULL, 0, 50, 84, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 60, 1),
		ROW(274, 'magic_protection_potion', 231, 0, 22, 0, 3, 3, 3, 0, NULL, 0, 50, 85, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 120, 1),
		ROW(275, 'greater_defense_potion', 231, 0, 23, 0, 3, 3, 3, 0, NULL, 0, 50, 86, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 250, 1),
		ROW(276, 'berserk_potion', 231, 0, 37, 0, 3, 3, 3, 0, NULL, 0, 50, 87, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 250, 1),
		ROW(277, 'invisibility_potion', 231, 0, 36, 0, 3, 3, 3, 0, NULL, 0, 50, 88, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 250, 1),
		ROW(278, 'unfreeze_potion', 231, 0, 28, 0, 3, 3, 3, 0, NULL, 0, 50, 90, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 200, 1),
		ROW(279, 'absolute_magic_protection_potion', 231, 0, 24, 0, 3, 3, 3, 0, NULL, 0, 50, 89, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 600, 1),
		ROW(280, 'recipe_note_small_rejuvenation_potion', 31, 0, 0, 0, 9, 3, 40, 0, NULL, 0, 10, 92, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 300, 0),
		ROW(281, 'recipe_note_big_rejuvenation_potion', 31, 0, 0, 0, 9, 3, 40, 0, NULL, 0, 10, 93, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 500, 0),
		ROW(282, 'recipe_note_greater_defense_potion', 31, 0, 0, 0, 9, 3, 40, 0, NULL, 0, 10, 94, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 200, 0),
		ROW(283, 'recipe_note_berserk_potion', 31, 0, 0, 0, 9, 3, 40, 0, NULL, 0, 10, 95, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 200, 0),
		ROW(284, 'recipe_note_invisibility_potion', 31, 0, 0, 0, 9, 3, 40, 0, NULL, 0, 10, 96, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 200, 0),
		ROW(285, 'recipe_note_unfreeze_potion', 31, 0, 0, 0, 9, 3, 40, 0, NULL, 0, 10, 97, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 200, 0),
		ROW(286, 'recipe_note_absolute_magic_protection_potion', 31, 0, 0, 0, 9, 3, 40, 0, NULL, 0, 10, 98, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 500, 0)
) AS `new` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`)
WHERE NOT EXISTS (SELECT 1 FROM `items` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`item_name` <=> `new`.`item_name` AND `o`.`display_id` <=> `new`.`display_id`);
INSERT INTO `recipes` (`id`, `internal_name`, `profession_id`, `required_skill`, `station_type`, `learn_mode`, `cook_ms`, `skill_gain_percent`)
SELECT `id`, `internal_name`, `profession_id`, `required_skill`, `station_type`, `learn_mode`, `cook_ms`, `skill_gain_percent` FROM (VALUES
		ROW(18, 'brew_small_health_potion', 6, 1, 2, 2, 3000, 100),
		ROW(19, 'brew_small_mana_potion', 6, 1, 2, 2, 3000, 100),
		ROW(20, 'brew_small_stamina_potion', 6, 1, 2, 2, 3000, 100),
		ROW(21, 'brew_cure_poison_potion', 6, 50, 2, 3, 3000, 100),
		ROW(22, 'brew_big_health_potion', 6, 100, 2, 3, 3000, 100),
		ROW(23, 'brew_big_mana_potion', 6, 100, 2, 3, 3000, 100),
		ROW(24, 'brew_big_stamina_potion', 6, 100, 2, 3, 3000, 100),
		ROW(25, 'brew_greater_health_potion', 6, 175, 2, 3, 3000, 100),
		ROW(26, 'brew_greater_mana_potion', 6, 175, 2, 3, 3000, 100),
		ROW(27, 'brew_greater_stamina_potion', 6, 175, 2, 3, 3000, 100),
		ROW(28, 'brew_small_rejuvenation_potion', 6, 325, 2, 4, 3000, 100),
		ROW(29, 'brew_big_rejuvenation_potion', 6, 400, 2, 4, 3000, 100),
		ROW(30, 'brew_defense_potion', 6, 100, 2, 3, 3000, 100),
		ROW(31, 'brew_magic_protection_potion', 6, 175, 2, 3, 3000, 100),
		ROW(32, 'brew_greater_defense_potion', 6, 250, 2, 4, 3000, 100),
		ROW(33, 'brew_berserk_potion', 6, 250, 2, 4, 3000, 100),
		ROW(34, 'brew_invisibility_potion', 6, 250, 2, 4, 3000, 100),
		ROW(35, 'brew_unfreeze_potion', 6, 250, 2, 4, 3000, 100),
		ROW(36, 'brew_absolute_magic_protection_potion', 6, 400, 2, 4, 3000, 100)
) AS `new` (`id`, `internal_name`, `profession_id`, `required_skill`, `station_type`, `learn_mode`, `cook_ms`, `skill_gain_percent`)
WHERE NOT EXISTS (SELECT 1 FROM `recipes` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`internal_name` <=> `new`.`internal_name`);
INSERT INTO `recipe_inputs` (`recipe_id`, `item_id`, `qty`) VALUES
	(18, 197, 2),
	(18, 255, 1),
	(18, 226, 1),
	(19, 199, 2),
	(19, 200, 1),
	(19, 255, 1),
	(19, 228, 1),
	(20, 203, 2),
	(20, 201, 1),
	(20, 255, 1),
	(21, 220, 1),
	(21, 222, 1),
	(21, 252, 1),
	(21, 255, 1),
	(22, 198, 2),
	(22, 210, 2),
	(22, 217, 1),
	(22, 255, 2),
	(22, 258, 1),
	(23, 209, 2),
	(23, 212, 1),
	(23, 200, 2),
	(23, 255, 2),
	(23, 232, 1),
	(24, 208, 2),
	(24, 215, 1),
	(24, 214, 1),
	(24, 255, 2),
	(24, 224, 1),
	(25, 204, 2),
	(25, 207, 1),
	(25, 198, 2),
	(25, 257, 1),
	(25, 255, 1),
	(26, 211, 2),
	(26, 218, 1),
	(26, 212, 2),
	(26, 231, 1),
	(26, 255, 1),
	(27, 213, 2),
	(27, 208, 2),
	(27, 234, 1),
	(27, 255, 1),
	(28, 206, 1),
	(28, 219, 1),
	(28, 221, 1),
	(28, 205, 1),
	(28, 231, 1),
	(28, 255, 1),
	(29, 206, 2),
	(29, 219, 2),
	(29, 205, 1),
	(29, 221, 1),
	(29, 257, 1),
	(29, 245, 1),
	(30, 217, 1),
	(30, 240, 2),
	(30, 256, 1),
	(30, 255, 1),
	(31, 218, 1),
	(31, 200, 2),
	(31, 229, 1),
	(31, 239, 1),
	(31, 255, 1),
	(32, 196, 1),
	(32, 207, 1),
	(32, 256, 2),
	(32, 247, 1),
	(32, 260, 1),
	(33, 216, 1),
	(33, 204, 1),
	(33, 238, 1),
	(33, 243, 2),
	(33, 257, 1),
	(34, 202, 1),
	(34, 216, 1),
	(34, 254, 1),
	(34, 243, 1),
	(34, 255, 1),
	(35, 196, 1),
	(35, 214, 2),
	(35, 252, 1),
	(35, 242, 1),
	(35, 233, 1),
	(36, 221, 2),
	(36, 196, 1),
	(36, 205, 1),
	(36, 229, 2),
	(36, 255, 1)
AS new ON DUPLICATE KEY UPDATE `qty` = new.`qty`;
INSERT INTO `recipe_outputs` (`recipe_id`, `item_id`, `qty`) VALUES
	(18, 41, 1),
	(19, 43, 1),
	(20, 45, 1),
	(21, 47, 1),
	(22, 42, 1),
	(23, 44, 1),
	(24, 46, 1),
	(25, 268, 1),
	(26, 269, 1),
	(27, 270, 1),
	(28, 271, 1),
	(29, 272, 1),
	(30, 273, 1),
	(31, 274, 1),
	(32, 275, 1),
	(33, 276, 1),
	(34, 277, 1),
	(35, 278, 1),
	(36, 279, 1)
AS new ON DUPLICATE KEY UPDATE `qty` = new.`qty`;
INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `spell_id`, `status_effect_id`, `recipe_id`, `value_min`, `value_max`, `cooldown_ms`)
SELECT `id`, `effect_name`, `kind`, `trigger_type`, `spell_id`, `status_effect_id`, `recipe_id`, `value_min`, `value_max`, `cooldown_ms` FROM (VALUES
		ROW(79, 'rejuvenate_15', 23, 1, NULL, NULL, NULL, 15, 15, 100),
		ROW(80, 'rejuvenate_30', 23, 1, NULL, NULL, NULL, 30, 30, 100),
		ROW(81, 'greater_heal', 1, 1, NULL, NULL, NULL, 100, 200, 100),
		ROW(82, 'greater_restore_mana', 7, 1, NULL, NULL, NULL, 100, 200, 100),
		ROW(83, 'greater_restore_stamina', 8, 1, NULL, NULL, NULL, 100, 200, 100),
		ROW(84, 'cast_defense_shield', 10, 1, 9, NULL, NULL, 0, 0, 100),
		ROW(85, 'cast_magic_protection', 10, 1, 11, NULL, NULL, 0, 0, 100),
		ROW(86, 'cast_greater_defense_shield', 10, 1, 10, NULL, NULL, 0, 0, 100),
		ROW(87, 'cast_berserk', 10, 1, 46, NULL, NULL, 0, 0, 100),
		ROW(88, 'cast_invisibility', 10, 1, 50, NULL, NULL, 0, 0, 100),
		ROW(89, 'cast_absolute_magic_protection', 10, 1, 43, NULL, NULL, 0, 0, 100),
		ROW(90, 'remove_chilled', 24, 1, NULL, 1, NULL, 0, 0, 100),
		ROW(91, 'opens_alchemy', 26, 1, NULL, NULL, NULL, 0, 0, 0),
		ROW(92, 'learn_recipe_small_rejuvenation_potion', 25, 1, NULL, NULL, 28, 0, 0, 100),
		ROW(93, 'learn_recipe_big_rejuvenation_potion', 25, 1, NULL, NULL, 29, 0, 0, 100),
		ROW(94, 'learn_recipe_greater_defense_potion', 25, 1, NULL, NULL, 32, 0, 0, 100),
		ROW(95, 'learn_recipe_berserk_potion', 25, 1, NULL, NULL, 33, 0, 0, 100),
		ROW(96, 'learn_recipe_invisibility_potion', 25, 1, NULL, NULL, 34, 0, 0, 100),
		ROW(97, 'learn_recipe_unfreeze_potion', 25, 1, NULL, NULL, 35, 0, 0, 100),
		ROW(98, 'learn_recipe_absolute_magic_protection_potion', 25, 1, NULL, NULL, 36, 0, 0, 100)
) AS `new` (`id`, `effect_name`, `kind`, `trigger_type`, `spell_id`, `status_effect_id`, `recipe_id`, `value_min`, `value_max`, `cooldown_ms`)
WHERE NOT EXISTS (SELECT 1 FROM `item_effects` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`effect_name` <=> `new`.`effect_name`);
INSERT INTO `shop_items` (`id`, `shop_id`, `item_id`, `sort_order`)
SELECT `id`, `shop_id`, `item_id`, `sort_order` FROM (VALUES
		ROW(373, 1, 267, 31)
) AS `new` (`id`, `shop_id`, `item_id`, `sort_order`)
WHERE NOT EXISTS (SELECT 1 FROM `shop_items` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`shop_id` <=> `new`.`shop_id` AND `o`.`item_id` <=> `new`.`item_id`);
UPDATE `herbs` SET `required_skill` = 100 WHERE `internal_name` IN ('bloodpoppy', 'redcurrant_bush', 'blueberry_bush') AND `required_skill` <> 100;
UPDATE `herbs` SET `required_skill` = 250 WHERE `internal_name` = 'nightshade' AND `required_skill` <> 250;
UPDATE `items` SET `value` = 20 WHERE `id` IN (198, 209, 210) AND `value` <> 20;
UPDATE `items` SET `value` = 80 WHERE `id` = 202 AND `value` <> 80;
UPDATE `herbs` SET `min_map_tier` = 1 WHERE `internal_name` IN ('starwort', 'cornflower', 'lavender', 'tansy', 'fiddlehead_fern', 'oyster_mushroom', 'puffball') AND `min_map_tier` <> 1;
UPDATE `herbs` SET `min_map_tier` = 2 WHERE `internal_name` IN ('bloodpoppy', 'redcurrant_bush', 'blueberry_bush', 'wild_grapevine', 'elder_bush', 'snowberry_bush', 'porcini', 'chanterelle', 'bloodroot', 'goldenseal', 'sloe_bush', 'sea_buckthorn', 'morel') AND `min_map_tier` <> 2;
UPDATE `herbs` SET `min_map_tier` = 3 WHERE `internal_name` IN ('monkshood', 'fly_agaric', 'nightshade') AND `min_map_tier` <> 3;
UPDATE `herbs` SET `min_map_tier` = 4 WHERE `internal_name` IN ('mandrake', 'ginseng', 'amethyst_deceiver', 'glowcap') AND `min_map_tier` <> 4;
UPDATE `maps` SET `difficulty_tier` = 1 WHERE `internal_name` IN ('travelerzone', 'afarm', 'aresdencity', 'adungeonlv1', 'dungeonlv2', 'efarm', 'elvinecity', 'edungeonlv1', 'heldenianrampart', 'rockyhighland', 'eternalfield', 'amiddlewestroad', 'amiddleeastroad', 'emiddlewestroad', 'emiddleeastroad') AND `difficulty_tier` <> 1;
UPDATE `maps` SET `difficulty_tier` = 2 WHERE `internal_name` IN ('promiseland', 'agardens', 'egardens', 'deathvalley', 'silentwood', 'middledungeon', 'middlemine', 'middleland') AND `difficulty_tier` <> 2;
UPDATE `maps` SET `difficulty_tier` = 3 WHERE `internal_name` IN ('bloodyisle', 'dungeonlv3', 'dungeonlv4', 'druncniancity', 'icebound', 'labyrinth', 'tohlv1') AND `difficulty_tier` <> 3;
UPDATE `maps` SET `difficulty_tier` = 4 WHERE `internal_name` IN ('landofcollapse', 'battlefield', 'infernia1', 'infernia2', 'procella', 'tohlv2', 'tohlv3') AND `difficulty_tier` <> 4;
UPDATE `maps` SET `herb_regrow_players` = 6 WHERE `internal_name` = 'bloodyisle' AND `herb_regrow_players` <> 6;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('profession.alchemy.name', 'enUS', 'Alchemy'),
	('profession.alchemy.description', 'enUS', 'Brew potions from herbs and creature parts in an alchemy bowl.'),
	('item.alchemy_bowl.name', 'enUS', 'Alchemy Bowl'),
	('item.alchemy_bowl.description', 'enUS', 'A bowl for mixing herbs and creature parts into potions. Use it to start brewing.'),
	('item.greater_health_potion.name', 'enUS', 'Greater Health Potion'),
	('item.greater_health_potion.description', 'enUS', 'A large flask of crimson draught that restores a great deal of health.'),
	('item.greater_mana_potion.name', 'enUS', 'Greater Mana Potion'),
	('item.greater_mana_potion.description', 'enUS', 'A large flask of blue draught that restores a great deal of mana.'),
	('item.greater_stamina_potion.name', 'enUS', 'Greater Stamina Potion'),
	('item.greater_stamina_potion.description', 'enUS', 'A large flask of green draught that restores a great deal of stamina.'),
	('item.small_rejuvenation_potion.name', 'enUS', 'Small Rejuvenation Potion'),
	('item.small_rejuvenation_potion.description', 'enUS', 'A violet vial that restores a share of your health and mana at once.'),
	('item.big_rejuvenation_potion.name', 'enUS', 'Big Rejuvenation Potion'),
	('item.big_rejuvenation_potion.description', 'enUS', 'A violet flask that restores a large share of your health and mana at once.'),
	('item.defense_potion.name', 'enUS', 'Defense Potion'),
	('item.defense_potion.description', 'enUS', 'Wards you against physical blows for a short while.'),
	('item.magic_protection_potion.name', 'enUS', 'Magic Protection Potion'),
	('item.magic_protection_potion.description', 'enUS', 'Wards you against spells for a short while.'),
	('item.greater_defense_potion.name', 'enUS', 'Greater Defense Potion'),
	('item.greater_defense_potion.description', 'enUS', 'A stronger ward against physical blows.'),
	('item.berserk_potion.name', 'enUS', 'Berserk Potion'),
	('item.berserk_potion.description', 'enUS', 'Drives you into a berserk rage.'),
	('item.invisibility_potion.name', 'enUS', 'Invisibility Potion'),
	('item.invisibility_potion.description', 'enUS', 'Hides you from sight until you are struck or act.'),
	('item.unfreeze_potion.name', 'enUS', 'Unfreeze Potion'),
	('item.unfreeze_potion.description', 'enUS', 'Shakes off the chill that slows you.'),
	('item.absolute_magic_protection_potion.name', 'enUS', 'Absolute Magic Protection Potion'),
	('item.absolute_magic_protection_potion.description', 'enUS', 'An unbreakable ward against spells.'),
	('item.recipe_note_small_rejuvenation_potion.name', 'enUS', 'Recipe: Small Rejuvenation Potion'),
	('item.recipe_note_small_rejuvenation_potion.description', 'enUS', 'A hastily written note. Read it to learn how to brew the Small Rejuvenation Potion.'),
	('item.recipe_note_big_rejuvenation_potion.name', 'enUS', 'Recipe: Big Rejuvenation Potion'),
	('item.recipe_note_big_rejuvenation_potion.description', 'enUS', 'A hastily written note. Read it to learn how to brew the Big Rejuvenation Potion.'),
	('item.recipe_note_greater_defense_potion.name', 'enUS', 'Recipe: Greater Defense Potion'),
	('item.recipe_note_greater_defense_potion.description', 'enUS', 'A hastily written note. Read it to learn how to brew the Greater Defense Potion.'),
	('item.recipe_note_berserk_potion.name', 'enUS', 'Recipe: Berserk Potion'),
	('item.recipe_note_berserk_potion.description', 'enUS', 'A hastily written note. Read it to learn how to brew the Berserk Potion.'),
	('item.recipe_note_invisibility_potion.name', 'enUS', 'Recipe: Invisibility Potion'),
	('item.recipe_note_invisibility_potion.description', 'enUS', 'A hastily written note. Read it to learn how to brew the Invisibility Potion.'),
	('item.recipe_note_unfreeze_potion.name', 'enUS', 'Recipe: Unfreeze Potion'),
	('item.recipe_note_unfreeze_potion.description', 'enUS', 'A hastily written note. Read it to learn how to brew the Unfreeze Potion.'),
	('item.recipe_note_absolute_magic_protection_potion.name', 'enUS', 'Recipe: Absolute Magic Protection Potion'),
	('item.recipe_note_absolute_magic_protection_potion.description', 'enUS', 'A hastily written note. Read it to learn how to brew the Absolute Magic Protection Potion.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
