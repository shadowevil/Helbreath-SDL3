-- release: 0.2.0-alpha
-- content sha256: dd8f576e2482dcb89f04ee65ea0ddb6e7622226a5e1a9f4645c9d90646e1fa35
-- content sha256 (name form): 6d9f460a4fc0ea5ef87b09cd8bb7c19e761c15a4575102d624d4cc9bb88901dd
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- Plate armour and set damage bonuses (user, 2026-10-12). Items 49-58 come from the user's Item Forge export
-- (Full Helm, Hauberk, Chestplate, the Knights and the Dark Knights pieces); no faction, no ammunition, no effect.
-- item_set_definitions gains physical_damage_bonus_pct / magic_damage_bonus_pct (the model adds them, default 0):
-- percent added to the wearer's physical (melee + bow) or spell damage while the set is complete. The warrior hero
-- sets get +10 physical, the mage hero sets +10 magic (their flameburst visual stays), and set 5 dark_knights
-- (items 55-58, all four worn) gives +5 physical and bonus_kind 2, dark_knight_shadow (visual). Also from the export: the
-- Baguette (effect 3) heals 5-10 and the Meat (effect 2) 10-20; and the hero helms, chestplates and hauberks take the
-- armour sub-types the new plate uses (18 helmet, 19 chestplate, 21 hauberk; they were 0). HB-0472: the hero robes
-- take sub-type 20 (robe), so the robe/pants rule sees them; and the blank categories are filled: the necklace and
-- ring are accessories (9; 23, 24), the fishing pole and pick axe tools (8; 25, 16), and the short sword, long sword,
-- hatchet and hammer take their weapon sub-types (13, 14, 15, 17); the santa costume is a body suit (26).
INSERT INTO `items` (`id`, `item_name`, `display_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `is_equippable`, `max_stack`, `max_usage`, `damage_min`, `damage_max`, `defense`, `sex_restriction`, `sell_price`, `buy_price`, `max_durability`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `recolor`, `color_id`, `ammo_sub_type`, `faction_restriction`) VALUES
	(49, 'full_helm', 194, 1, 1, 2, 18, 1, 1, 0, 0, 0, 10, 0, 250, 250, 300, 0, 0, 0, 0, 0, 0, 0, 0),
	(50, 'hauberk', 145, 3, 1, 2, 21, 1, 1, 0, 0, 0, 12, 0, 250, 250, 300, 0, 0, 0, 0, 0, 0, 0, 0),
	(51, 'chestplate', 149, 2, 1, 2, 19, 1, 1, 0, 0, 0, 18, 0, 350, 350, 300, 0, 0, 0, 0, 0, 0, 0, 0),
	(52, 'knights_plate_leggings', 153, 4, 1, 2, 6, 1, 1, 0, 0, 0, 18, 0, 350, 350, 300, 0, 0, 0, 0, 0, 0, 0, 0),
	(53, 'knights_full_helm', 194, 1, 1, 2, 18, 1, 1, 0, 0, 0, 12, 0, 250, 250, 300, 0, 0, 0, 0, 0, 0, 0, 0),
	(54, 'knights_hauberk', 145, 3, 1, 2, 21, 1, 1, 0, 0, 0, 16, 0, 250, 250, 300, 0, 0, 0, 0, 0, 0, 0, 0),
	(55, 'dark_knights_chestplate', 149, 2, 1, 2, 19, 1, 1, 0, 0, 0, 45, 0, 350, 350, 300, 0, 0, 0, 0, 0, 0, 0, 0),
	(56, 'dark_knights_plate_leggings', 153, 4, 1, 2, 6, 1, 1, 0, 0, 0, 28, 0, 350, 350, 300, 0, 0, 0, 0, 0, 0, 0, 0),
	(57, 'dark_knights_full_helm', 194, 1, 1, 2, 18, 1, 1, 0, 0, 0, 18, 0, 1000, 1000, 300, 0, 0, 0, 0, 0, 0, 0, 0),
	(58, 'dark_knights_hauberk', 145, 3, 1, 2, 21, 1, 1, 0, 0, 0, 22, 0, 1250, 1250, 300, 0, 0, 0, 0, 0, 0, 0, 0);
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.full_helm.name', 'enUS', 'Full Helm'),
	('item.hauberk.name', 'enUS', 'Hauberk'),
	('item.chestplate.name', 'enUS', 'Chestplate'),
	('item.knights_plate_leggings.name', 'enUS', 'Knights Plate Leggings'),
	('item.knights_full_helm.name', 'enUS', 'Knights Full Helm'),
	('item.knights_hauberk.name', 'enUS', 'Knights Hauberk'),
	('item.dark_knights_chestplate.name', 'enUS', 'Dark Knights Chestplate'),
	('item.dark_knights_plate_leggings.name', 'enUS', 'Dark Knights Plate Leggings'),
	('item.dark_knights_full_helm.name', 'enUS', 'Dark Knights Full Helm'),
	('item.dark_knights_hauberk.name', 'enUS', 'Dark Knights Hauberk'),
	('item.set.dark_knights.name', 'enUS', 'Dark Knights Set');
UPDATE `item_set_definitions` SET `physical_damage_bonus_pct` = 10 WHERE `id` IN (1, 3);
UPDATE `item_set_definitions` SET `magic_damage_bonus_pct` = 10 WHERE `id` IN (2, 4);
INSERT INTO `item_set_definitions` (`id`, `set_name`, `pieces_required`, `physical_damage_bonus_pct`, `magic_damage_bonus_pct`, `bonus_kind`) VALUES
	(5, 'dark_knights', 4, 5, 0, 2);
INSERT INTO `item_sets` (`set_id`, `item_id`) VALUES
	(5, 55),
	(5, 56),
	(5, 57),
	(5, 58);
UPDATE `item_effects` SET `value_min` = 5, `value_max` = 10 WHERE `id` = 3;
UPDATE `item_effects` SET `value_min` = 10, `value_max` = 20 WHERE `id` = 2;
UPDATE `items` SET `item_sub_type` = 18 WHERE `id` IN (21, 22);
UPDATE `items` SET `item_sub_type` = 19 WHERE `id` IN (25, 26);
UPDATE `items` SET `item_sub_type` = 21 WHERE `id` IN (29, 30);
UPDATE `items` SET `item_sub_type` = 20 WHERE `id` IN (27, 28);
UPDATE `items` SET `item_type` = 9, `item_sub_type` = 23 WHERE `id` = 16;
UPDATE `items` SET `item_type` = 9, `item_sub_type` = 24 WHERE `id` = 17;
UPDATE `items` SET `item_type` = 8, `item_sub_type` = 25 WHERE `id` = 13;
UPDATE `items` SET `item_type` = 8, `item_sub_type` = 16 WHERE `id` = 14;
UPDATE `items` SET `item_sub_type` = 13 WHERE `id` = 3;
UPDATE `items` SET `item_sub_type` = 14 WHERE `id` = 4;
UPDATE `items` SET `item_sub_type` = 15 WHERE `id` = 5;
UPDATE `items` SET `item_sub_type` = 17 WHERE `id` = 40;
UPDATE `items` SET `item_sub_type` = 26 WHERE `id` = 48;
