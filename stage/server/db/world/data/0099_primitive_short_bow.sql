-- release: 0.4.0-alpha
-- content sha256: 6c8007f558d06f719f2ec510a56d860b90952869c1a0e09737ef86fbef5f500b
-- content sha256 (name form): 29144f71335ef1093b744c410a1ad345171ece6731e24afb1ea509c1ee43c854
-- HB-0630 (user, 2026-10-18: "Those two are ready to add"): the Primitive Short Bow, copied field for field from the
-- Item Forge doc 0132 - the short bow (6) with lower damage. Item 132: equip 13 (both hands, as every bow), wood
-- (material 2), a weapon (item_type 1) of sub-type 10 bow training Archery (mastery 7), firing arrows (ammo_sub_type
-- 11, as short_bow), damage 1-4, durability 300, display 19 (short_bow's), dyable, no effects.
-- Tom the smith sells every bow (user, 2026-10-18: "all primitive items will be value of 50"): value 50, is_sellable 1,
-- listed in shop 2 tom_smithy as shop_items 371 (after the fire bow, sort 35) at 50 gold, the price matching value as
-- for every other shop row.
-- Re-running converges: every row upserts by key.

INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`) VALUES
	(132, 'primitive_short_bow', 19, 1, 0, 13, 2, 1, 10, 11, 1, 1, 0, 0, 0, 0, 0, 300, 1, 4, 0, 7, 0, 0, 0, 0, 0, 50, 1)
AS n ON DUPLICATE KEY UPDATE
	`item_name` = n.`item_name`,
	`display_id` = n.`display_id`,
	`is_dyable` = n.`is_dyable`,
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

INSERT INTO `shop_items` (`id`, `shop_id`, `item_id`, `sort_order`) VALUES
	(371, 2, 132, 35)
AS n ON DUPLICATE KEY UPDATE `shop_id` = n.`shop_id`, `item_id` = n.`item_id`, `sort_order` = n.`sort_order`;

INSERT INTO `shop_item_costs` (`shop_item_id`, `currency_item_id`, `amount`) VALUES
	(371, 1, 50)
AS n ON DUPLICATE KEY UPDATE `amount` = n.`amount`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.primitive_short_bow.name', 'enUS', 'Primitive Short Bow'),
	('item.primitive_short_bow.description', 'enUS', 'A rough wooden short bow.')
AS n ON DUPLICATE KEY UPDATE `text` = n.`text`;
