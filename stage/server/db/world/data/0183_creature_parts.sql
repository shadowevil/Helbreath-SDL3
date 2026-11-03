-- release: 0.4.5-alpha
-- HB-0831: the 1999 creature parts. The 38 items of Item.cfg 188-225 (snake, ant, cyclops, helbound, orc, ogre, scorpion, skeleton,
--   slime, stone golem, troll parts, plus a lump of clay), as items 223-260 in the 1999 order with displays 47-84 (the art that already existed), and six cooked
--   meats (items 261-266, displays 451-456) with their cooking recipes 12-17.
--   No drop tables (HB-0132). The English names and descriptions go in the localization table.
-- How the 1999 columns were read (Game.cpp item loading): price is column 16 and its sign is the for-sale flag (a negative price
--   means shops do not SELL the item to players, the player can still sell it); the price itself is abs(). Every part here is
--   negative, so no shop stocks them, and `value` is that abs price (the amount the shops' buy side is based on). Meat hunger is the
--   third effect value of the meat line (Meat = 10, SnakeMeat 20, CyclopsMeat 30, OrcMeat 5, OgreMeat 50, ScorpionMeat 25, TrollMeat 50).
-- Meats: the six raw meats are cooking ingredients exactly like raw_meat 135 (item_type 6, sub_type 7, material 6, no profession_id - that marks a tool - stack 25),
--   not edible raw. Each cooks into its cooked variant (item_type 3, sub_type 7, material 6, stack 100, max_usage 1, like cooked_meat 10).
--   Cooked meats use their own item_effects rows 73-78 (kind 2 satiate hunger, value range hunger..2*hunger, the mapping that gives
--   Meat 10 -> item_effects 2's 10..20) and recipes 12-17 (cooking, station 1, required_skill 1, 2000 ms, 100 percent gain, all like recipe 11).
--   Raw meat value is the 1999 price; cooked meats sell low like other food, value 10 each (cooked_meat 10).
-- Non-meat parts: item_type 6, sub_type 39, stack 100, sellable, no profession; material 5 (leather) for the hides and skins, 13 for
--   the other body parts, 0 (none) for the lump of clay and the stone golem piece.
-- New magic values: items.item_sub_type 39 = creature part; items.material_type 13 = animal body part (bone, tooth, claw, organ, ...);
--   item_effects rows 73-78 satiate_hunger_<meat> (kind 2, an existing kind).
-- Collision guard: items, item_effects and recipes are plain INSERTs of the rows whose key + identity is not already present; another
--   row on one of these ids is NOT overwritten, the duplicate-key error stops the boot. Re-running inserts nothing; the links and
--   names upsert by their key.
INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `cooldown_ms`)
SELECT `id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `cooldown_ms` FROM (VALUES
		ROW(73, 'satiate_hunger_snake_meat', 2, 1, 20, 40, 1000),
		ROW(74, 'satiate_hunger_cyclops_meat', 2, 1, 30, 60, 1000),
		ROW(75, 'satiate_hunger_orc_meat', 2, 1, 5, 10, 1000),
		ROW(76, 'satiate_hunger_ogre_meat', 2, 1, 50, 100, 1000),
		ROW(77, 'satiate_hunger_scorpion_meat', 2, 1, 25, 50, 1000),
		ROW(78, 'satiate_hunger_troll_meat', 2, 1, 50, 100, 1000)
) AS `new` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `cooldown_ms`)
WHERE NOT EXISTS (SELECT 1 FROM `item_effects` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`effect_name` <=> `new`.`effect_name`);
INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`)
SELECT `id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable` FROM (VALUES
		ROW(223, 'snake_meat', 47, 0, 0, 0, 6, 6, 7, 0, NULL, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 57, 1),
		ROW(224, 'snake_skin', 48, 0, 0, 0, 5, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 175, 1),
		ROW(225, 'snake_teeth', 49, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 55, 1),
		ROW(226, 'snake_tongue', 50, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 50, 1),
		ROW(227, 'ant_leg', 51, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 32, 1),
		ROW(228, 'ant_feeler', 52, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 34, 1),
		ROW(229, 'cyclops_eye', 53, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 170, 1),
		ROW(230, 'cyclops_hand_edge', 54, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 270, 1),
		ROW(231, 'cyclops_heart', 55, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 160, 1),
		ROW(232, 'cyclops_meat', 56, 0, 0, 0, 6, 6, 7, 0, NULL, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 90, 1),
		ROW(233, 'cyclops_leather', 57, 0, 0, 0, 5, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 600, 1),
		ROW(234, 'helbound_heart', 58, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 90, 1),
		ROW(235, 'helbound_leather', 59, 0, 0, 0, 5, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 320, 1),
		ROW(236, 'helbound_tail', 60, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 70, 1),
		ROW(237, 'helbound_teeth', 61, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 70, 1),
		ROW(238, 'helbound_claw', 62, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 70, 1),
		ROW(239, 'helbound_tongue', 63, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 75, 1),
		ROW(240, 'lump_of_clay', 64, 0, 0, 0, 0, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 95, 1),
		ROW(241, 'orc_meat', 65, 0, 0, 0, 6, 6, 7, 0, NULL, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 50, 1),
		ROW(242, 'orc_leather', 66, 0, 0, 0, 5, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 193, 1),
		ROW(243, 'orc_teeth', 67, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 56, 1),
		ROW(244, 'ogre_hair', 68, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 230, 1),
		ROW(245, 'ogre_heart', 69, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 340, 1),
		ROW(246, 'ogre_meat', 70, 0, 0, 0, 6, 6, 7, 0, NULL, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 200, 1),
		ROW(247, 'ogre_leather', 71, 0, 0, 0, 5, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 840, 1),
		ROW(248, 'ogre_teeth', 72, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 215, 1),
		ROW(249, 'ogre_claw', 73, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 215, 1),
		ROW(250, 'scorpion_pincers', 74, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 50, 1),
		ROW(251, 'scorpion_meat', 75, 0, 0, 0, 6, 6, 7, 0, NULL, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 55, 1),
		ROW(252, 'scorpion_sting', 76, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 55, 1),
		ROW(253, 'scorpion_skin', 77, 0, 0, 0, 5, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 90, 1),
		ROW(254, 'skeleton_bones', 78, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 50, 1),
		ROW(255, 'slime_jelly', 79, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1),
		ROW(256, 'stone_golem_piece', 80, 0, 0, 0, 0, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 50, 1),
		ROW(257, 'troll_heart', 81, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 145, 1),
		ROW(258, 'troll_meat', 82, 0, 0, 0, 6, 6, 7, 0, NULL, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 180, 1),
		ROW(259, 'troll_leather', 83, 0, 0, 0, 5, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 335, 1),
		ROW(260, 'troll_claw', 84, 0, 0, 0, 13, 6, 39, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 70, 1),
		ROW(261, 'cooked_snake_meat', 451, 0, 0, 0, 6, 3, 7, 0, NULL, 0, 100, 73, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1),
		ROW(262, 'cooked_cyclops_meat', 452, 0, 0, 0, 6, 3, 7, 0, NULL, 0, 100, 74, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1),
		ROW(263, 'cooked_orc_meat', 453, 0, 0, 0, 6, 3, 7, 0, NULL, 0, 100, 75, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1),
		ROW(264, 'cooked_ogre_meat', 454, 0, 0, 0, 6, 3, 7, 0, NULL, 0, 100, 76, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1),
		ROW(265, 'cooked_scorpion_meat', 455, 0, 0, 0, 6, 3, 7, 0, NULL, 0, 100, 77, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1),
		ROW(266, 'cooked_troll_meat', 456, 0, 0, 0, 6, 3, 7, 0, NULL, 0, 100, 78, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1)
) AS `new` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`)
WHERE NOT EXISTS (SELECT 1 FROM `items` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`item_name` <=> `new`.`item_name` AND `o`.`display_id` <=> `new`.`display_id`);
INSERT INTO `recipes` (`id`, `internal_name`, `profession_id`, `required_skill`, `station_type`, `cook_ms`, `skill_gain_percent`)
SELECT `id`, `internal_name`, `profession_id`, `required_skill`, `station_type`, `cook_ms`, `skill_gain_percent` FROM (VALUES
		ROW(12, 'cook_snake_meat', 2, 1, 1, 2000, 100),
		ROW(13, 'cook_cyclops_meat', 2, 1, 1, 2000, 100),
		ROW(14, 'cook_orc_meat', 2, 1, 1, 2000, 100),
		ROW(15, 'cook_ogre_meat', 2, 1, 1, 2000, 100),
		ROW(16, 'cook_scorpion_meat', 2, 1, 1, 2000, 100),
		ROW(17, 'cook_troll_meat', 2, 1, 1, 2000, 100)
) AS `new` (`id`, `internal_name`, `profession_id`, `required_skill`, `station_type`, `cook_ms`, `skill_gain_percent`)
WHERE NOT EXISTS (SELECT 1 FROM `recipes` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`internal_name` <=> `new`.`internal_name`);
INSERT INTO `recipe_inputs` (`recipe_id`, `item_id`, `qty`) VALUES
	(12, 223, 1),
	(13, 232, 1),
	(14, 241, 1),
	(15, 246, 1),
	(16, 251, 1),
	(17, 258, 1)
AS new ON DUPLICATE KEY UPDATE `qty` = new.`qty`;
INSERT INTO `recipe_outputs` (`recipe_id`, `item_id`, `qty`) VALUES
	(12, 261, 1),
	(13, 262, 1),
	(14, 263, 1),
	(15, 264, 1),
	(16, 265, 1),
	(17, 266, 1)
AS new ON DUPLICATE KEY UPDATE `qty` = new.`qty`;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.snake_meat.name', 'enUS', 'Snake Meat'),
	('item.snake_meat.description', 'enUS', 'A strip of raw snake meat, ready for a cooking fire.'),
	('item.cooked_snake_meat.name', 'enUS', 'Cooked Snake Meat'),
	('item.cooked_snake_meat.description', 'enUS', 'A cut of snake meat cooked over a fire.'),
	('item.snake_skin.name', 'enUS', 'Snake Skin'),
	('item.snake_skin.description', 'enUS', 'A ridged scale of snake skin. Merchants buy it.'),
	('item.snake_teeth.name', 'enUS', 'Snake Teeth'),
	('item.snake_teeth.description', 'enUS', 'Needle-thin fangs from a snake. Merchants buy them.'),
	('item.snake_tongue.name', 'enUS', 'Snake Tongue'),
	('item.snake_tongue.description', 'enUS', 'A forked snake tongue. Merchants buy it.'),
	('item.ant_leg.name', 'enUS', 'Ant Leg'),
	('item.ant_leg.description', 'enUS', 'A jointed leg from a giant ant. Merchants buy it.'),
	('item.ant_feeler.name', 'enUS', 'Ant Feeler'),
	('item.ant_feeler.description', 'enUS', 'A long feeler from a giant ant. Merchants buy it.'),
	('item.cyclops_eye.name', 'enUS', 'Cyclops Eye'),
	('item.cyclops_eye.description', 'enUS', 'The great single eye of a cyclops. Merchants buy it.'),
	('item.cyclops_hand_edge.name', 'enUS', 'Cyclops Hand Edge'),
	('item.cyclops_hand_edge.description', 'enUS', 'A hardened edge of a cyclops hand. Merchants buy it.'),
	('item.cyclops_heart.name', 'enUS', 'Cyclops Heart'),
	('item.cyclops_heart.description', 'enUS', 'The heavy heart of a cyclops. Merchants buy it.'),
	('item.cyclops_meat.name', 'enUS', 'Cyclops Meat'),
	('item.cyclops_meat.description', 'enUS', 'A thick cut of raw cyclops meat, ready for a cooking fire.'),
	('item.cooked_cyclops_meat.name', 'enUS', 'Cooked Cyclops Meat'),
	('item.cooked_cyclops_meat.description', 'enUS', 'A cut of cyclops meat cooked over a fire.'),
	('item.cyclops_leather.name', 'enUS', 'Cyclops Leather'),
	('item.cyclops_leather.description', 'enUS', 'A thick hide of cyclops leather. Merchants buy it.'),
	('item.helbound_heart.name', 'enUS', 'Helbound Heart'),
	('item.helbound_heart.description', 'enUS', 'The dark heart of a helbound. Merchants buy it.'),
	('item.helbound_leather.name', 'enUS', 'Helbound Leather'),
	('item.helbound_leather.description', 'enUS', 'A tough hide of helbound leather. Merchants buy it.'),
	('item.helbound_tail.name', 'enUS', 'Helbound Tail'),
	('item.helbound_tail.description', 'enUS', 'The bristled tail of a helbound. Merchants buy it.'),
	('item.helbound_teeth.name', 'enUS', 'Helbound Teeth'),
	('item.helbound_teeth.description', 'enUS', 'Sharp teeth from a helbound. Merchants buy them.'),
	('item.helbound_claw.name', 'enUS', 'Helbound Claw'),
	('item.helbound_claw.description', 'enUS', 'A curved claw from a helbound. Merchants buy it.'),
	('item.helbound_tongue.name', 'enUS', 'Helbound Tongue'),
	('item.helbound_tongue.description', 'enUS', 'The long tongue of a helbound. Merchants buy it.'),
	('item.lump_of_clay.name', 'enUS', 'Lump of Clay'),
	('item.lump_of_clay.description', 'enUS', 'A damp lump of clay. Merchants buy it.'),
	('item.orc_meat.name', 'enUS', 'Orc Meat'),
	('item.orc_meat.description', 'enUS', 'A coarse cut of raw orc meat, ready for a cooking fire.'),
	('item.cooked_orc_meat.name', 'enUS', 'Cooked Orc Meat'),
	('item.cooked_orc_meat.description', 'enUS', 'A cut of orc meat cooked over a fire.'),
	('item.orc_leather.name', 'enUS', 'Orc Leather'),
	('item.orc_leather.description', 'enUS', 'A rough hide of orc leather. Merchants buy it.'),
	('item.orc_teeth.name', 'enUS', 'Orc Teeth'),
	('item.orc_teeth.description', 'enUS', 'Yellowed teeth from an orc. Merchants buy them.'),
	('item.ogre_hair.name', 'enUS', 'Ogre Hair'),
	('item.ogre_hair.description', 'enUS', 'A coarse tuft of ogre hair. Merchants buy it.'),
	('item.ogre_heart.name', 'enUS', 'Ogre Heart'),
	('item.ogre_heart.description', 'enUS', 'The huge heart of an ogre. Merchants buy it.'),
	('item.ogre_meat.name', 'enUS', 'Ogre Meat'),
	('item.ogre_meat.description', 'enUS', 'A heavy slab of raw ogre meat, ready for a cooking fire.'),
	('item.cooked_ogre_meat.name', 'enUS', 'Cooked Ogre Meat'),
	('item.cooked_ogre_meat.description', 'enUS', 'A cut of ogre meat cooked over a fire.'),
	('item.ogre_leather.name', 'enUS', 'Ogre Leather'),
	('item.ogre_leather.description', 'enUS', 'A thick hide of ogre leather. Merchants buy it.'),
	('item.ogre_teeth.name', 'enUS', 'Ogre Teeth'),
	('item.ogre_teeth.description', 'enUS', 'Large teeth from an ogre. Merchants buy them.'),
	('item.ogre_claw.name', 'enUS', 'Ogre Claw'),
	('item.ogre_claw.description', 'enUS', 'A thick claw from an ogre. Merchants buy it.'),
	('item.scorpion_pincers.name', 'enUS', 'Scorpion Pincers'),
	('item.scorpion_pincers.description', 'enUS', 'A pair of scorpion pincers. Merchants buy them.'),
	('item.scorpion_meat.name', 'enUS', 'Scorpion Meat'),
	('item.scorpion_meat.description', 'enUS', 'A cut of raw scorpion meat, ready for a cooking fire.'),
	('item.cooked_scorpion_meat.name', 'enUS', 'Cooked Scorpion Meat'),
	('item.cooked_scorpion_meat.description', 'enUS', 'A cut of scorpion meat cooked over a fire.'),
	('item.scorpion_sting.name', 'enUS', 'Scorpion Sting'),
	('item.scorpion_sting.description', 'enUS', 'The barbed stinger of a scorpion. Merchants buy it.'),
	('item.scorpion_skin.name', 'enUS', 'Scorpion Skin'),
	('item.scorpion_skin.description', 'enUS', 'A plate of scorpion skin. Merchants buy it.'),
	('item.skeleton_bones.name', 'enUS', 'Skeleton Bones'),
	('item.skeleton_bones.description', 'enUS', 'A bundle of old bones. Merchants buy them.'),
	('item.slime_jelly.name', 'enUS', 'Slime Jelly'),
	('item.slime_jelly.description', 'enUS', 'A wobbling blob of slime jelly. Merchants buy it.'),
	('item.stone_golem_piece.name', 'enUS', 'Stone Golem Piece'),
	('item.stone_golem_piece.description', 'enUS', 'A chunk broken from a stone golem. Merchants buy it.'),
	('item.troll_heart.name', 'enUS', 'Troll Heart'),
	('item.troll_heart.description', 'enUS', 'The tough heart of a troll. Merchants buy it.'),
	('item.troll_meat.name', 'enUS', 'Troll Meat'),
	('item.troll_meat.description', 'enUS', 'A stringy cut of raw troll meat, ready for a cooking fire.'),
	('item.cooked_troll_meat.name', 'enUS', 'Cooked Troll Meat'),
	('item.cooked_troll_meat.description', 'enUS', 'A cut of troll meat cooked over a fire.'),
	('item.troll_leather.name', 'enUS', 'Troll Leather'),
	('item.troll_leather.description', 'enUS', 'A rubbery hide of troll leather. Merchants buy it.'),
	('item.troll_claw.name', 'enUS', 'Troll Claw'),
	('item.troll_claw.description', 'enUS', 'A long claw from a troll. Merchants buy it.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
