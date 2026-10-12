-- release: 0.2.0-alpha
-- content sha256: f8a5a251b7b98a69aa6e86d2917fc0ef7ff4467b159a99843fd0bc502df43553
-- content sha256 (name form): e86c505697077c2fdc728d47005eaa8033b07d38dd837f85f7395b605daefc39
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- Knights and Dark Knights armour take a fixed tint (user, 2026-10-12). Two item colours (appearance_colors usage 6):
-- 5 = Dark Knights charcoal, near-black with a faint cold blue; 6 = Knights burnished gold. Items 52-54 take the gold,
-- 55-58 the charcoal, through items.color_id; recolor stays 0, as on every tinted item so far (the potions) - recolor
-- is the player-may-recolour flag, not the tint. Item 59 knights_chestplate is added: item 51's chestplate with the gold.
-- Knights is a tint, not a set.
INSERT INTO `appearance_colors` (`usage`, `id`, `red`, `green`, `blue`) VALUES
	(6, 5, 40, 40, 52),
	(6, 6, 185, 150, 70);
INSERT INTO `items` (`id`, `item_name`, `display_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `is_equippable`, `max_stack`, `max_usage`, `damage_min`, `damage_max`, `defense`, `sex_restriction`, `sell_price`, `buy_price`, `max_durability`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `recolor`, `color_id`, `ammo_sub_type`, `faction_restriction`) VALUES
	(59, 'knights_chestplate', 149, 2, 1, 2, 19, 1, 1, 0, 0, 0, 18, 0, 350, 350, 300, 0, 0, 0, 0, 0, 6, 0, 0);
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.knights_chestplate.name', 'enUS', 'Knights Chestplate');
UPDATE `items` SET `color_id` = 6 WHERE `id` IN (52, 53, 54);
UPDATE `items` SET `color_id` = 5 WHERE `id` IN (55, 56, 57, 58);
