-- release: 0.4.5-alpha
-- HB-0839: the five dye flowers. Every coloured dye leaves the shops (0225) and becomes an alchemy discovery (0224); its
--   ingredients are a white, black, red, green and blue flower picked from the wild like the other herbs.
-- Adds: items 305-309 (item_type 6, sub_type 38 herb, material 12 plant, stack 100, value 5, as items 196-222), the gatherable
--   plants gameobjects 1206-1210 (category 5, no footprint rows), herbs 28-32 (group 1 flower, yield 1, required_skill 1,
--   spawn_weight 1, min_map_tier 1: every herbalist can pick them and they spawn as often as the common flowers), the
--   gameobject_herbs links and the English names.
-- Art: PLACEHOLDER. The five items share the placeholder item display 458 (bag and ground) until their own art is baked; the plants
--   reuse existing herb node displays 1590 / 1595 / 1591 / 1596 / 1592 (starwort, nightshade, bloodpoppy, fiddlehead, cornflower).
--   Real art later repoints these rows.
-- New magic values: none (every value is an existing herbs / items enum).
-- Collision guard: items, gameobjects and herbs are plain INSERTs of rows whose key + identity is not already present; another
--   row on one of our ids is NOT overwritten (the duplicate-key error stops the boot). Links and names upsert by their key.
INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`)
SELECT `id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable` FROM (VALUES
		ROW(305, 'white_flower', 458, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 5, 1),
		ROW(306, 'black_flower', 458, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 5, 1),
		ROW(307, 'red_flower', 458, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 5, 1),
		ROW(308, 'green_flower', 458, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 5, 1),
		ROW(309, 'blue_flower', 458, 0, 0, 0, 12, 6, 38, 0, NULL, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 5, 1)
) AS `new` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`)
WHERE NOT EXISTS (SELECT 1 FROM `items` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`item_name` <=> `new`.`item_name` AND `o`.`display_id` <=> `new`.`display_id`);
INSERT INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`)
SELECT `id`, `display_id`, `color_id`, `no_see_through`, `category` FROM (VALUES
		ROW(1206, 1590, NULL, 1, 5),
		ROW(1207, 1595, NULL, 1, 5),
		ROW(1208, 1591, NULL, 1, 5),
		ROW(1209, 1596, NULL, 1, 5),
		ROW(1210, 1592, NULL, 1, 5)
) AS `new` (`id`, `display_id`, `color_id`, `no_see_through`, `category`)
WHERE NOT EXISTS (SELECT 1 FROM `gameobjects` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`display_id` <=> `new`.`display_id` AND `o`.`category` <=> `new`.`category`);
INSERT INTO `herbs` (`id`, `internal_name`, `herb_group`, `item_id`, `yield_qty`, `required_skill`, `spawn_weight`)
SELECT `id`, `internal_name`, `herb_group`, `item_id`, `yield_qty`, `required_skill`, `spawn_weight` FROM (VALUES
		ROW(28, 'white_flower', 1, 305, 1, 1, 1),
		ROW(29, 'black_flower', 1, 306, 1, 1, 1),
		ROW(30, 'red_flower', 1, 307, 1, 1, 1),
		ROW(31, 'green_flower', 1, 308, 1, 1, 1),
		ROW(32, 'blue_flower', 1, 309, 1, 1, 1)
) AS `new` (`id`, `internal_name`, `herb_group`, `item_id`, `yield_qty`, `required_skill`, `spawn_weight`)
WHERE NOT EXISTS (SELECT 1 FROM `herbs` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`internal_name` <=> `new`.`internal_name`);
INSERT INTO `gameobject_herbs` (`gameobject_id`, `herb_id`) VALUES
	(1206, 28),
	(1207, 29),
	(1208, 30),
	(1209, 31),
	(1210, 32)
AS new ON DUPLICATE KEY UPDATE `herb_id` = new.`herb_id`;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.white_flower.name', 'enUS', 'White Flower'),
	('item.white_flower.description', 'enUS', 'A pale white bloom. Alchemy lightens a dye with it.'),
	('item.black_flower.name', 'enUS', 'Black Flower'),
	('item.black_flower.description', 'enUS', 'A dark, nearly black bloom. Alchemy darkens a dye with it.'),
	('item.red_flower.name', 'enUS', 'Red Flower'),
	('item.red_flower.description', 'enUS', 'A bright red bloom. Alchemy brews it into red dye.'),
	('item.green_flower.name', 'enUS', 'Green Flower'),
	('item.green_flower.description', 'enUS', 'A green bloom. Alchemy brews it into green dye.'),
	('item.blue_flower.name', 'enUS', 'Blue Flower'),
	('item.blue_flower.description', 'enUS', 'A bright blue bloom. Alchemy brews it into blue dye.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
