-- release: 0.3.1-alpha
-- content sha256: 09594d5d7b8b6a3833593eb1b00a332012d73bec02c1a89b3f3fa4f68e14c0ee
-- content sha256 (name form): 3e031cb033cdf35635f1188571413f1fa09769def4658f63e17a7c5c8b6372c8
-- HB-0589: a TEMPORARY test item, Frostmourne (id 115), to put new weapon art (display id 375) in a player's
-- hands. It is the Flameburge (id 78, 0083) row column for column - same type, slot, dice, durability, mastery and
-- value, no effects - with only its display id and name its own. Flameburge has no item_effects, set or other
-- linked row, so nothing else is copied, and no shop lists it: it is granted by hand. Retiring it later takes a
-- new migration that first removes the players' copies (X1 is NO ACTION).
-- Re-running converges: the item and its names upsert by key.

INSERT INTO `items` (`id`, `item_name`, `display_id`, `recolor`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`) VALUES
	(115, 'frostmourne', 375, 0, 0, 9, 1, 1, 14, 0, 1, 1, 0, 0, 0, 0, 0, 1000, 2, 22, 0, 2, 0, 0, 0, 0, 0, 700, 1)
AS n ON DUPLICATE KEY UPDATE
	`item_name` = n.`item_name`,
	`display_id` = n.`display_id`,
	`recolor` = n.`recolor`,
	`color_id` = n.`color_id`,
	`equip_position` = n.`equip_position`,
	`material_type` = n.`material_type`,
	`item_type` = n.`item_type`,
	`item_sub_type` = n.`item_sub_type`,
	`ammo_sub_type` = n.`ammo_sub_type`,
	`is_equippable` = n.`is_equippable`,
	`max_stack` = n.`max_stack`,
	`effect_id1` = n.`effect_id1`,
	`effect_id2` = n.`effect_id2`,
	`effect_id3` = n.`effect_id3`,
	`effect_id4` = n.`effect_id4`,
	`max_usage` = n.`max_usage`,
	`max_durability` = n.`max_durability`,
	`damage_min` = n.`damage_min`,
	`damage_max` = n.`damage_max`,
	`defense` = n.`defense`,
	`mastery_id` = n.`mastery_id`,
	`sex_restriction` = n.`sex_restriction`,
	`faction_restriction` = n.`faction_restriction`,
	`unique_equipped_limit` = n.`unique_equipped_limit`,
	`is_unique` = n.`is_unique`,
	`bind_type` = n.`bind_type`,
	`value` = n.`value`,
	`is_sellable` = n.`is_sellable`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.frostmourne.name', 'enUS', 'Frostmourne'),
	('item.frostmourne.description', 'enUS', 'A great two-handed runeblade, its edge rimed with frost that never melts.')
AS n ON DUPLICATE KEY UPDATE `text` = n.`text`;
