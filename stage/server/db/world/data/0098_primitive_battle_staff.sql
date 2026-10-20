-- release: 0.4.0-alpha
-- content sha256: 6ffe458fc70e50721ba823533e99368830d1c68d50116ba5226800cd1c236063
-- content sha256 (name form): 75814224a95d6e27193194ff2c37865ea2c18cad927b08f1eabd1943fa15038c
-- HB-0630 (user, 2026-10-18): the Primitive Battle Staff and its cast-on-attack property. New codes in
-- shared/game/item.h: effect_trigger 5 on_attack, item_effect 12 cast_on_attack (value_min = the spells.id cast at the
-- struck target, free of mana, wind-up and cooldown; value_max = value_min, a band of one spell,
-- as cast_recall 48).
-- item_effects 69 cast_magic_missile_on_attack: kind 12, trigger 5, value_min = value_max = Magic Missile, looked up by
-- spell_name so the id is never hard-coded here; no row is written if that spell is missing, and the item's effect
-- slot then names nothing - the server's boot validation refuses that.
-- Item 133 (132 is the Item Forge's draft Primitive Short Bow): two hands (equip 9, so no shield), a weapon of
-- sub-type 12 wand (the staff and wand family: there is no staff sub-type) training Staff and Wand (mastery 6), wood,
-- damage 1-4, durability 300, display 375. No weight or level-requirement column exists. Modelled on magic_wand (15).
-- The wizard sells it (user, 2026-10-18: "all primitive items will be value of 50"): value 50, is_sellable 1, listed in
-- shop 3 gandalf_wizard_goods as shop_items 370 (after the five wands) at 50 gold, the price matching value as for
-- every other shop row.
-- Re-running converges: every row upserts by key.

INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `cooldown_ms`)
SELECT * FROM (
	SELECT 69 AS `id`, 'cast_magic_missile_on_attack' AS `effect_name`, 12 AS `kind`, 5 AS `trigger_type`,
		s.`id` AS `value_min`, s.`id` AS `value_max`, 0 AS `cooldown_ms`
	FROM `spells` s WHERE s.`spell_name` = 'magic_missile'
) AS n
ON DUPLICATE KEY UPDATE `effect_name` = n.`effect_name`, `kind` = n.`kind`, `trigger_type` = n.`trigger_type`,
	`value_min` = n.`value_min`, `value_max` = n.`value_max`, `cooldown_ms` = n.`cooldown_ms`;

INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`) VALUES
	(133, 'primitive_battle_staff', 375, 0, 0, 9, 2, 1, 12, 0, 1, 1, 69, 0, 0, 0, 0, 300, 1, 4, 0, 6, 0, 0, 0, 0, 0, 50, 1)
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
	(370, 3, 133, 5)
AS n ON DUPLICATE KEY UPDATE `shop_id` = n.`shop_id`, `item_id` = n.`item_id`, `sort_order` = n.`sort_order`;

INSERT INTO `shop_item_costs` (`shop_item_id`, `currency_item_id`, `amount`) VALUES
	(370, 1, 50)
AS n ON DUPLICATE KEY UPDATE `amount` = n.`amount`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('effect.cast_on_attack.description', 'enUS', 'Casts {spell} with each attack.'),
	('item.primitive_battle_staff.name', 'enUS', 'Primitive Battle Staff'),
	('item.primitive_battle_staff.description', 'enUS', 'A rough two-handed staff that looses a bolt of magic with every blow.')
AS n ON DUPLICATE KEY UPDATE `text` = n.`text`;
