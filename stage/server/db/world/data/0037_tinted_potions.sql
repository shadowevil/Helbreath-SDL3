-- release: 0.2.0-alpha
-- content sha256: b8c4c338418eb235296bbf03a40a048871d06136ee0b34f8474b9aab00b966a4
-- content sha256 (name form): 43718f22efc44c8ba3c84b5b9741fb50f196e3257708bc441bc5cd3ec1f8dcd5
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0450: Small Mana and Small Stamina Potions (and the Big potions below), drawn from one masked potion art (display_id 371) and tinted by
-- the item's own colour (items.color_id -> appearance_colors usage 6 `item`).
--   appearance_colors usage 6 (item): id 1 potion blue (mana), id 2 potion green (stamina).
--   item_effects 42 small_restore_mana (kind 7 restore_mana) and 43 small_restore_stamina (kind 8 restore_stamina) mirror
--   1 small_heal: trigger 1 (on_item_use), cooldown 1000 ms, band 5-35.
--   items 61 / 62 mirror 3 small_health_potion (stack 50, one use, sell 100, buy 120) except effect_id1, display_id and
--   color_id. They follow the last used ids (items 60, item_effects 41). The health potion keeps its own art (display 33).
-- Big Health / Mana / Stamina Potions (user, 2026-10-11): one larger masked art (display_id 372), band 1.5x the small one,
-- rounded up: 8-53. Effects 44 big_heal (kind 1), 45 big_restore_mana (7), 46 big_restore_stamina (8), trigger and cooldown
-- as the small ones; items 63..65. buy_price 180 (1.5x the small 120); sell 100 as every item; stack and use as the small.
--   appearance_colors (6, 3) potion red tints the big health potion; mana and stamina share ids 1 / 2 with the small ones.
INSERT INTO `appearance_colors` (`usage`, `id`, `red`, `green`, `blue`) VALUES
	(6, 1, 40, 90, 220),
	(6, 2, 60, 180, 70),
	(6, 3, 200, 35, 35);

INSERT INTO `item_effects` (`id`, `effect_name`, `cooldown_ms`, `kind`, `trigger_type`, `value_min`, `value_max`) VALUES
	(42, 'small_restore_mana', 1000, 7, 1, 5, 35),
	(43, 'small_restore_stamina', 1000, 8, 1, 5, 35),
	(44, 'big_heal', 1000, 1, 1, 8, 53),
	(45, 'big_restore_mana', 1000, 7, 1, 8, 53),
	(46, 'big_restore_stamina', 1000, 8, 1, 8, 53);

INSERT INTO `items` (`id`, `item_name`, `display_id`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `is_equippable`, `max_stack`, `max_usage`, `damage_min`, `damage_max`, `defense`, `sex_restriction`, `sell_price`, `buy_price`, `max_durability`, `ammo_type`, `effect_id1`) VALUES
	(61, 'small_mana_potion', 371, 1, 0, 3, 3, 3, 0, 50, 1, 0, 0, 0, 0, 100, 120, 0, 0, 42),
	(62, 'small_stamina_potion', 371, 2, 0, 3, 3, 3, 0, 50, 1, 0, 0, 0, 0, 100, 120, 0, 0, 43),
	(63, 'big_health_potion', 372, 3, 0, 3, 3, 3, 0, 50, 1, 0, 0, 0, 0, 100, 180, 0, 0, 44),
	(64, 'big_mana_potion', 372, 1, 0, 3, 3, 3, 0, 50, 1, 0, 0, 0, 0, 100, 180, 0, 0, 45),
	(65, 'big_stamina_potion', 372, 2, 0, 3, 3, 3, 0, 50, 1, 0, 0, 0, 0, 100, 180, 0, 0, 46);

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('effect.restore_mana.description', 'enUS', 'Restores {value_min}-{value_max} mana.'),
	('effect.restore_stamina.description', 'enUS', 'Restores {value_min}-{value_max} stamina.'),
	('item.small_mana_potion.name', 'enUS', 'Small Mana Potion'),
	('item.small_mana_potion.description', 'enUS', 'A small vial of blue liquid that restores a little mana when drunk.'),
	('item.small_stamina_potion.name', 'enUS', 'Small Stamina Potion'),
	('item.small_stamina_potion.description', 'enUS', 'A small vial of green liquid that restores a little stamina when drunk.'),
	('item.big_health_potion.name', 'enUS', 'Big Health Potion'),
	('item.big_health_potion.description', 'enUS', 'A large vial of red liquid that restores a good deal of health when drunk.'),
	('item.big_mana_potion.name', 'enUS', 'Big Mana Potion'),
	('item.big_mana_potion.description', 'enUS', 'A large vial of blue liquid that restores a good deal of mana when drunk.'),
	('item.big_stamina_potion.name', 'enUS', 'Big Stamina Potion'),
	('item.big_stamina_potion.description', 'enUS', 'A large vial of green liquid that restores a good deal of stamina when drunk.');
