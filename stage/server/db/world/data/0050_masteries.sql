-- release: 0.3.0-alpha
-- content sha256: 574b4c21b9dc878eef6bffe11b705184e0ee68c8feadbf0a51c561cb897eb53f
-- content sha256 (name form): 1bee9eec79a09bded944b6838ad4e2f4ed00bda44948435a8a0dffa3871bb452
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0489: the mastery roster (skills plan sect. 7.7, user 2026-10-12). masteries ids 0-15, fixed: id 0 Hand to hand is
-- the default an unarmed attack trains. mastery_group 0 melee, 1 ranged, 2 magic, 3 defense; gain_type 0 attack, 1 block,
-- 2 magic cast, 3 resist of the mastery's element (spells.element: 0 magic, 1 earth, 2 lightning, 3 fire, 4 ice),
-- 4 poison-tick resist. The six resistances start every character at 5. mastery_rank_bonuses: rank 100 enables critical
-- strikes (bonus_kind 1, label mastery_bonus.1.label) on the eight physical attack masteries. items.mastery_id is set from the sub-type as a first
-- pass (the user retunes per item in the Item Forge): dagger and short_sword 1, long_sword 2, one_handed_axe 4, hammer on
-- a weapon 5, wand 6, bow 7, shield 9; everything else keeps the default 0.
INSERT INTO `masteries` (`id`, `internal_name`, `mastery_group`, `gain_type`, `element`, `start_mastery`, `sort_order`) VALUES
	(0, 'hand_to_hand', 0, 0, NULL, 0, 0),
	(1, 'short_sword', 0, 0, NULL, 0, 1),
	(2, 'long_sword', 0, 0, NULL, 0, 2),
	(3, 'fencing', 0, 0, NULL, 0, 3),
	(4, 'axe', 0, 0, NULL, 0, 4),
	(5, 'hammer', 0, 0, NULL, 0, 5),
	(6, 'staff_and_wand', 0, 0, NULL, 0, 6),
	(7, 'archery', 1, 0, NULL, 0, 7),
	(8, 'magic', 2, 2, NULL, 0, 8),
	(9, 'shield', 3, 1, NULL, 0, 9),
	(10, 'magic_resistance', 3, 3, 0, 5, 10),
	(11, 'fire_resistance', 3, 3, 3, 5, 11),
	(12, 'earth_resistance', 3, 3, 1, 5, 12),
	(13, 'ice_resistance', 3, 3, 4, 5, 13),
	(14, 'lightning_resistance', 3, 3, 2, 5, 14),
	(15, 'poison_resistance', 3, 4, NULL, 5, 15)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `internal_name` = new.`internal_name`, `mastery_group` = new.`mastery_group`, `gain_type` = new.`gain_type`, `element` = new.`element`, `start_mastery` = new.`start_mastery`, `sort_order` = new.`sort_order`;

INSERT INTO `mastery_rank_bonuses` (`mastery_id`, `rank`, `bonus_kind`) VALUES
	(0, 100, 1),
	(1, 100, 1),
	(2, 100, 1),
	(3, 100, 1),
	(4, 100, 1),
	(5, 100, 1),
	(6, 100, 1),
	(7, 100, 1)
AS new ON DUPLICATE KEY UPDATE `mastery_id` = new.`mastery_id`, `rank` = new.`rank`, `bonus_kind` = new.`bonus_kind`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('mastery.hand_to_hand.name', 'enUS', 'Hand to hand'),
	('mastery.hand_to_hand.description', 'enUS', 'Fighting with bare hands. Trained by attacking with no weapon.'),
	('mastery.short_sword.name', 'enUS', 'Short sword'),
	('mastery.short_sword.description', 'enUS', 'Daggers and short swords. Trained by attacking with them.'),
	('mastery.long_sword.name', 'enUS', 'Long sword'),
	('mastery.long_sword.description', 'enUS', 'Long swords and great swords. Trained by attacking with them.'),
	('mastery.fencing.name', 'enUS', 'Fencing'),
	('mastery.fencing.description', 'enUS', 'Rapiers and thrusting blades. Trained by attacking with them.'),
	('mastery.axe.name', 'enUS', 'Axe'),
	('mastery.axe.description', 'enUS', 'Axes of one and two hands. Trained by attacking with them.'),
	('mastery.hammer.name', 'enUS', 'Hammer'),
	('mastery.hammer.description', 'enUS', 'Hammers and maces. Trained by attacking with them.'),
	('mastery.staff_and_wand.name', 'enUS', 'Staff and Wand'),
	('mastery.staff_and_wand.description', 'enUS', 'Staves and wands as weapons. Trained by attacking with them.'),
	('mastery.archery.name', 'enUS', 'Archery'),
	('mastery.archery.description', 'enUS', 'Bows. Trained by shooting them.'),
	('mastery.magic.name', 'enUS', 'Magic'),
	('mastery.magic.description', 'enUS', 'Spellcasting. Trained by casting spells.'),
	('mastery.shield.name', 'enUS', 'Shield'),
	('mastery.shield.description', 'enUS', 'Blocking with a shield. Trained by blocking blows.'),
	('mastery.magic_resistance.name', 'enUS', 'Magic resistance'),
	('mastery.magic_resistance.description', 'enUS', 'Shrugging off spells with no element. Trained by resisting them.'),
	('mastery.fire_resistance.name', 'enUS', 'Fire resistance'),
	('mastery.fire_resistance.description', 'enUS', 'Shrugging off fire spells. Trained by resisting them.'),
	('mastery.earth_resistance.name', 'enUS', 'Earth resistance'),
	('mastery.earth_resistance.description', 'enUS', 'Shrugging off earth spells. Trained by resisting them.'),
	('mastery.ice_resistance.name', 'enUS', 'Ice resistance'),
	('mastery.ice_resistance.description', 'enUS', 'Shrugging off ice spells. Trained by resisting them.'),
	('mastery.lightning_resistance.name', 'enUS', 'Lightning resistance'),
	('mastery.lightning_resistance.description', 'enUS', 'Shrugging off lightning spells. Trained by resisting them.'),
	('mastery.poison_resistance.name', 'enUS', 'Poison resistance'),
	('mastery.poison_resistance.description', 'enUS', 'Shrugging off poison. Trained by resisting its ticks.'),
	('mastery_bonus.1.label', 'enUS', 'Master - critical strikes')
AS new ON DUPLICATE KEY UPDATE `key` = new.`key`, `locale` = new.`locale`, `text` = new.`text`;

UPDATE `items` SET `mastery_id` = 1 WHERE `item_sub_type` IN (1, 13);
UPDATE `items` SET `mastery_id` = 2 WHERE `item_sub_type` = 14;
UPDATE `items` SET `mastery_id` = 4 WHERE `item_sub_type` = 15;
UPDATE `items` SET `mastery_id` = 5 WHERE `item_sub_type` = 17 AND `item_type` = 1;
UPDATE `items` SET `mastery_id` = 6 WHERE `item_sub_type` = 12;
UPDATE `items` SET `mastery_id` = 7 WHERE `item_sub_type` = 10;
UPDATE `items` SET `mastery_id` = 9 WHERE `item_sub_type` = 2;
