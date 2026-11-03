-- release: 0.4.5-alpha
-- HB-0815: Herbalism, the third gathering profession. Pick wild plants by hand (no tool, no weapon) for herbs: 27 herbs in five
--   groups (flower, root, berry bush, mushroom, glowcap), spawned from the terrain by the server's herb spawner.
-- Adds: profession 5 (Mining's and Wood Gathering's numbers), Marta's trainer offering 4113 (she already teaches Cooking and
--   Fishing), the 27 herb items 196-222 (as tree_log elsewhere: item_type 6, sub_type 38 = herb, material 12 = plant, no profession,
--   stack 100, value by rank 5/10/20/40/80/160), the 31 plant gameobjects 1175-1205 (category 5, displays 1589-1619, NO footprint
--   rows: plants never block), the 27 herbs and 31 gameobject_herbs links, maps.herb_density (50 on the wild maps and the rock
--   dungeons, 25 on middledungeon and middlemine, 0 elsewhere), and the English names.
-- New magic values: professions.id 5 = herbalism; items.item_sub_type 38 = herb; items.material_type 12 = plant;
--   herbs.herb_group 1 flower, 2 root, 3 berry, 4 mushroom, 5 glowcap.
-- herbs.required_skill is the rank's skill step (1, 50, 100, 175, 250, 325). The columns herbs / gameobject_herbs /
--   maps.herb_density come from the model (Schemata builds them before this runs).
-- Collision guard: professions, offerings, items, gameobjects and herbs are plain INSERTs of the rows whose key + identity is not
--   already present. A re-run finds every row and inserts nothing; another row sitting on one of our ids is NOT overwritten, the
--   duplicate-key error stops the boot instead (resolve it by renumbering, never by rewriting the other row).
-- Re-running converges: the links and names upsert by their key, the density update touches only rows that differ.
INSERT INTO `professions` (`id`, `internal_name`, `kind`, `skill_max`, `top_step_cost`, `learn_cost_gold`)
SELECT `id`, `internal_name`, `kind`, `skill_max`, `top_step_cost`, `learn_cost_gold` FROM (VALUES
		ROW(5, 'herbalism', 1, 400, 2500, 1000)
) AS `new` (`id`, `internal_name`, `kind`, `skill_max`, `top_step_cost`, `learn_cost_gold`)
WHERE NOT EXISTS (SELECT 1 FROM `professions` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`internal_name` <=> `new`.`internal_name`);
INSERT INTO `npc_offerings` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order`)
SELECT `id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order` FROM (VALUES
		ROW(4113, 53, 9, NULL, NULL, NULL, 5, 4)
) AS `new` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order`)
WHERE NOT EXISTS (SELECT 1 FROM `npc_offerings` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`creature_id` <=> `new`.`creature_id` AND `o`.`profession_id` <=> `new`.`profession_id`);
INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`)
SELECT `id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable` FROM (VALUES
		ROW(196, 'monkshood_flower', 424, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 80, 1),
		ROW(197, 'starwort_blossom', 425, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 5, 1),
		ROW(198, 'bloodpoppy_petals', 426, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1),
		ROW(199, 'cornflower_blossom', 427, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 5, 1),
		ROW(200, 'lavender_sprig', 428, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 5, 1),
		ROW(201, 'tansy_flowers', 429, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 5, 1),
		ROW(202, 'nightshade_berries', 430, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 40, 1),
		ROW(203, 'fiddlehead', 431, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 5, 1),
		ROW(204, 'bloodroot', 432, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 40, 1),
		ROW(205, 'mandrake_root', 433, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 160, 1),
		ROW(206, 'ginseng_root', 434, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 160, 1),
		ROW(207, 'goldenseal_root', 435, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 40, 1),
		ROW(208, 'wild_grapes', 436, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 20, 1),
		ROW(209, 'blueberries', 437, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1),
		ROW(210, 'redcurrants', 438, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1),
		ROW(211, 'sloe_berries', 439, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 40, 1),
		ROW(212, 'elderberries', 440, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 20, 1),
		ROW(213, 'buckthorn_berries', 441, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 40, 1),
		ROW(214, 'snowberries', 442, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 20, 1),
		ROW(215, 'porcini_cap', 443, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 20, 1),
		ROW(216, 'fly_agaric_cap', 444, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 80, 1),
		ROW(217, 'chanterelle', 445, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 20, 1),
		ROW(218, 'morel', 446, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 40, 1),
		ROW(219, 'deceiver_cap', 447, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 160, 1),
		ROW(220, 'oyster_cap', 448, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1),
		ROW(221, 'glowcap', 449, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 160, 1),
		ROW(222, 'puffball', 450, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1)
) AS `new` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`)
WHERE NOT EXISTS (SELECT 1 FROM `items` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`item_name` <=> `new`.`item_name` AND `o`.`display_id` <=> `new`.`display_id`);
INSERT INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`)
SELECT `id`, `display_id`, `color_id`, `no_see_through`, `category` FROM (VALUES
		ROW(1175, 1589, NULL, 1, 5),
		ROW(1176, 1590, NULL, 1, 5),
		ROW(1177, 1591, NULL, 1, 5),
		ROW(1178, 1592, NULL, 1, 5),
		ROW(1179, 1593, NULL, 1, 5),
		ROW(1180, 1594, NULL, 1, 5),
		ROW(1181, 1595, NULL, 1, 5),
		ROW(1182, 1596, NULL, 1, 5),
		ROW(1183, 1597, NULL, 1, 5),
		ROW(1184, 1598, NULL, 1, 5),
		ROW(1185, 1599, NULL, 1, 5),
		ROW(1186, 1600, NULL, 1, 5),
		ROW(1187, 1601, NULL, 1, 5),
		ROW(1188, 1602, NULL, 1, 5),
		ROW(1189, 1603, NULL, 1, 5),
		ROW(1190, 1604, NULL, 1, 5),
		ROW(1191, 1605, NULL, 1, 5),
		ROW(1192, 1606, NULL, 1, 5),
		ROW(1193, 1607, NULL, 1, 5),
		ROW(1194, 1608, NULL, 1, 5),
		ROW(1195, 1609, NULL, 1, 5),
		ROW(1196, 1610, NULL, 1, 5),
		ROW(1197, 1611, NULL, 1, 5),
		ROW(1198, 1612, NULL, 1, 5),
		ROW(1199, 1613, NULL, 1, 5),
		ROW(1200, 1614, NULL, 1, 5),
		ROW(1201, 1615, NULL, 1, 5),
		ROW(1202, 1616, NULL, 1, 5),
		ROW(1203, 1617, NULL, 1, 5),
		ROW(1204, 1618, NULL, 1, 5),
		ROW(1205, 1619, NULL, 1, 5)
) AS `new` (`id`, `display_id`, `color_id`, `no_see_through`, `category`)
WHERE NOT EXISTS (SELECT 1 FROM `gameobjects` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`display_id` <=> `new`.`display_id` AND `o`.`category` <=> `new`.`category`);
INSERT INTO `herbs` (`id`, `internal_name`, `herb_group`, `item_id`, `yield_qty`, `required_skill`, `spawn_weight`)
SELECT `id`, `internal_name`, `herb_group`, `item_id`, `yield_qty`, `required_skill`, `spawn_weight` FROM (VALUES
		ROW(1, 'monkshood', 1, 196, 1, 250, 1),
		ROW(2, 'starwort', 1, 197, 1, 1, 1),
		ROW(3, 'bloodpoppy', 1, 198, 1, 50, 1),
		ROW(4, 'cornflower', 1, 199, 1, 1, 1),
		ROW(5, 'lavender', 1, 200, 1, 1, 1),
		ROW(6, 'tansy', 1, 201, 1, 1, 1),
		ROW(7, 'nightshade', 1, 202, 1, 175, 1),
		ROW(8, 'fiddlehead_fern', 1, 203, 1, 1, 1),
		ROW(9, 'bloodroot', 2, 204, 1, 175, 1),
		ROW(10, 'mandrake', 2, 205, 1, 325, 1),
		ROW(11, 'ginseng', 2, 206, 1, 325, 1),
		ROW(12, 'goldenseal', 2, 207, 1, 175, 1),
		ROW(13, 'wild_grapevine', 3, 208, 1, 100, 1),
		ROW(14, 'blueberry_bush', 3, 209, 1, 50, 1),
		ROW(15, 'redcurrant_bush', 3, 210, 1, 50, 1),
		ROW(16, 'sloe_bush', 3, 211, 1, 175, 1),
		ROW(17, 'elder_bush', 3, 212, 1, 100, 1),
		ROW(18, 'sea_buckthorn', 3, 213, 1, 175, 1),
		ROW(19, 'snowberry_bush', 3, 214, 1, 100, 1),
		ROW(20, 'porcini', 4, 215, 1, 100, 1),
		ROW(21, 'fly_agaric', 4, 216, 1, 250, 1),
		ROW(22, 'chanterelle', 4, 217, 1, 100, 1),
		ROW(23, 'morel', 4, 218, 1, 175, 1),
		ROW(24, 'amethyst_deceiver', 4, 219, 1, 325, 1),
		ROW(25, 'oyster_mushroom', 4, 220, 1, 50, 1),
		ROW(26, 'glowcap', 5, 221, 1, 325, 1),
		ROW(27, 'puffball', 4, 222, 1, 50, 1)
) AS `new` (`id`, `internal_name`, `herb_group`, `item_id`, `yield_qty`, `required_skill`, `spawn_weight`)
WHERE NOT EXISTS (SELECT 1 FROM `herbs` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`internal_name` <=> `new`.`internal_name`);
INSERT INTO `gameobject_herbs` (`gameobject_id`, `herb_id`) VALUES
	(1175, 1),
	(1176, 2),
	(1177, 3),
	(1178, 4),
	(1179, 5),
	(1180, 6),
	(1181, 7),
	(1182, 8),
	(1183, 9),
	(1184, 9),
	(1185, 10),
	(1186, 10),
	(1187, 11),
	(1188, 11),
	(1189, 12),
	(1190, 12),
	(1191, 13),
	(1192, 14),
	(1193, 15),
	(1194, 16),
	(1195, 17),
	(1196, 18),
	(1197, 19),
	(1198, 20),
	(1199, 21),
	(1200, 22),
	(1201, 23),
	(1202, 24),
	(1203, 25),
	(1204, 26),
	(1205, 27)
AS new ON DUPLICATE KEY UPDATE `herb_id` = new.`herb_id`;
UPDATE `maps` SET `herb_density` = 50 WHERE `internal_name` IN ('travelerzone', 'promiseland', 'afarm', 'efarm', 'agardens', 'egardens', 'middleland', 'procella', 'bloodyisle', 'battlefield', 'heldenianrampart', 'rockyhighland', 'eternalfield', 'silentwood', 'icebound', 'amiddlewestroad', 'amiddleeastroad', 'emiddlewestroad', 'emiddleeastroad', 'adungeonlv1', 'edungeonlv1', 'dungeonlv2', 'dungeonlv3', 'dungeonlv4', 'tohlv1', 'tohlv2', 'tohlv3') AND `herb_density` <> 50;
UPDATE `maps` SET `herb_density` = 25 WHERE `internal_name` IN ('middledungeon', 'middlemine') AND `herb_density` <> 25;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('profession.herbalism.name', 'enUS', 'Herbalism'),
	('profession.herbalism.description', 'enUS', 'Pick wild plants by hand to gather herbs.'),
	('item.monkshood_flower.name', 'enUS', 'Monkshood Flower'),
	('item.monkshood_flower.description', 'enUS', 'The hooded blue-violet bloom of the monkshood.'),
	('item.starwort_blossom.name', 'enUS', 'Starwort Blossom'),
	('item.starwort_blossom.description', 'enUS', 'A small star-shaped blossom.'),
	('item.bloodpoppy_petals.name', 'enUS', 'Bloodpoppy Petals'),
	('item.bloodpoppy_petals.description', 'enUS', 'Deep red petals from a wild poppy.'),
	('item.cornflower_blossom.name', 'enUS', 'Cornflower Blossom'),
	('item.cornflower_blossom.description', 'enUS', 'A bright blue cornflower bloom.'),
	('item.lavender_sprig.name', 'enUS', 'Lavender Sprig'),
	('item.lavender_sprig.description', 'enUS', 'A fragrant sprig of wild lavender.'),
	('item.tansy_flowers.name', 'enUS', 'Tansy Flowers'),
	('item.tansy_flowers.description', 'enUS', 'Yellow button flowers with a sharp, bitter scent.'),
	('item.nightshade_berries.name', 'enUS', 'Nightshade Berries'),
	('item.nightshade_berries.description', 'enUS', 'Glossy dark berries from the nightshade plant.'),
	('item.fiddlehead.name', 'enUS', 'Fiddlehead'),
	('item.fiddlehead.description', 'enUS', 'A tightly curled young fern frond.'),
	('item.bloodroot.name', 'enUS', 'Bloodroot'),
	('item.bloodroot.description', 'enUS', 'A red-sapped root dug from the forest floor.'),
	('item.mandrake_root.name', 'enUS', 'Mandrake Root'),
	('item.mandrake_root.description', 'enUS', 'A forked root said to look like a small person.'),
	('item.ginseng_root.name', 'enUS', 'Ginseng Root'),
	('item.ginseng_root.description', 'enUS', 'A pale, knobbly root prized by healers.'),
	('item.goldenseal_root.name', 'enUS', 'Goldenseal Root'),
	('item.goldenseal_root.description', 'enUS', 'A yellow root with a bitter taste.'),
	('item.wild_grapes.name', 'enUS', 'Wild Grapes'),
	('item.wild_grapes.description', 'enUS', 'A bunch of small, tart wild grapes.'),
	('item.blueberries.name', 'enUS', 'Blueberries'),
	('item.blueberries.description', 'enUS', 'Plump blueberries from the bush.'),
	('item.redcurrants.name', 'enUS', 'Redcurrants'),
	('item.redcurrants.description', 'enUS', 'Tart red berries that hang in small clusters.'),
	('item.sloe_berries.name', 'enUS', 'Sloe Berries'),
	('item.sloe_berries.description', 'enUS', 'Dusty blue-black berries that pucker the mouth.'),
	('item.elderberries.name', 'enUS', 'Elderberries'),
	('item.elderberries.description', 'enUS', 'Small dark berries from the elder bush.'),
	('item.buckthorn_berries.name', 'enUS', 'Buckthorn Berries'),
	('item.buckthorn_berries.description', 'enUS', 'Bright orange berries from the sea buckthorn.'),
	('item.snowberries.name', 'enUS', 'Snowberries'),
	('item.snowberries.description', 'enUS', 'Soft white berries from the snowberry bush.'),
	('item.porcini_cap.name', 'enUS', 'Porcini Cap'),
	('item.porcini_cap.description', 'enUS', 'The thick brown cap of a porcini mushroom.'),
	('item.fly_agaric_cap.name', 'enUS', 'Fly Agaric Cap'),
	('item.fly_agaric_cap.description', 'enUS', 'A red cap flecked with white.'),
	('item.chanterelle.name', 'enUS', 'Chanterelle'),
	('item.chanterelle.description', 'enUS', 'A golden, trumpet-shaped mushroom.'),
	('item.morel.name', 'enUS', 'Morel'),
	('item.morel.description', 'enUS', 'A honeycombed mushroom cap.'),
	('item.deceiver_cap.name', 'enUS', 'Deceiver Cap'),
	('item.deceiver_cap.description', 'enUS', 'A small violet mushroom cap.'),
	('item.oyster_cap.name', 'enUS', 'Oyster Cap'),
	('item.oyster_cap.description', 'enUS', 'A pale, fan-shaped mushroom cap.'),
	('item.glowcap.name', 'enUS', 'Glowcap'),
	('item.glowcap.description', 'enUS', 'A mushroom that glows faintly in the dark.'),
	('item.puffball.name', 'enUS', 'Puffball'),
	('item.puffball.description', 'enUS', 'A round white mushroom that bursts into spores.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
