-- release: 0.1.2-alpha
-- content sha256: 18becddddd80ed1a4fd2a7dbc92f3ae54f4f44e4d3a82c1d011f65279d92c7bc
-- content sha256 (name form): 03bb722ba0dc2f46c8b8ca8fd643458fc75dd3325789fb0c476a15c20e695fe6
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0375: the first ranged weapon and its ammunition, and the model's new items.ammo_type column
-- (game::ammo_type in shared/game/item.h: 0 none, 1 arrow). On a ranged weapon it is the ammunition the
-- weapon consumes; on an ammunition item it is the kind it is. The schema pass adds the column (NOT NULL,
-- default 0), so every existing item reads 0 and this file only states the two new rows.
--   17 long_bow (display 202): weapon (1), sub-type bow (10), two-handed (9), wood (2), equippable, damage
--      1..7, durability 800, buy 200, no stack, uses arrows. sell_price 100 is the flat value every other
--      weapon, shield and garment carries.
--   18 arrow (display 21): ammunition (7), sub-type arrow (11), no equip slot, wood (2), not equippable,
--      damage 1..4, stacks to 1000, buy 1, an arrow. sell_price 0 = not sellable (item_service.h): the shop
--      pays sell_price x quantity, so the default 100 would pay 100,000 gold for a full stack.
-- Ids 17 and 18 follow the table's last row (16, wizard_hat); neither id was ever used for other content.
INSERT INTO `items` (`id`, `item_name`, `display_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `is_equippable`, `max_stack`, `effect_id`, `effect_value1`, `effect_value2`, `effect_type`, `max_usage`, `damage_min`, `damage_max`, `defense`, `sex_restriction`, `sell_price`, `buy_price`, `max_durability`, `ammo_type`) VALUES
	(17, 'long_bow', 202, 9, 2, 1, 10, 1, 1, 0, 0, 0, 0, 0, 1, 7, 0, 0, 100, 200, 800, 1),
	(18, 'arrow', 21, 0, 2, 7, 11, 0, 1000, 0, 0, 0, 0, 0, 1, 4, 0, 0, 0, 1, 0, 1);
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.arrow.description', 'enUS', 'An arrow for a bow.'),
	('item.arrow.name', 'enUS', 'Arrow'),
	('item.long_bow.description', 'enUS', 'A long wooden bow.'),
	('item.long_bow.name', 'enUS', 'Long Bow');
