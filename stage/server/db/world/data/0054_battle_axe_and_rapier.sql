-- release: 0.3.0-alpha
-- HB-0491 (user, 2026-10-13): two Item Forge weapons on the new sub-types (src/shared/game/item.h): item_sub_type 28
-- two_handed_axe and 29 fencing. 60 battle_axe, two hands (equip 9), trains Axe (mastery 4); 61 rapier, right hand
-- (equip 8), trains Fencing (mastery 3). No effects. enUS names as every item: item.<item_name>.name.
INSERT INTO `items` (`id`, `item_name`, `display_id`, `recolor`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `sell_price`, `buy_price`) VALUES
	(60, 'battle_axe', 186, 0, 0, 9, 1, 1, 28, 0, 1, 1, 0, 0, 0, 0, 0, 1000, 18, 42, 0, 4, 0, 0, 2500, 2500),
	(61, 'rapier', 8, 0, 0, 8, 1, 1, 29, 0, 1, 1, 0, 0, 0, 0, 0, 500, 12, 24, 0, 3, 0, 0, 1000, 1000)
AS new ON DUPLICATE KEY UPDATE `item_name` = new.`item_name`, `display_id` = new.`display_id`, `recolor` = new.`recolor`, `color_id` = new.`color_id`, `equip_position` = new.`equip_position`, `material_type` = new.`material_type`, `item_type` = new.`item_type`, `item_sub_type` = new.`item_sub_type`, `ammo_sub_type` = new.`ammo_sub_type`, `is_equippable` = new.`is_equippable`, `max_stack` = new.`max_stack`, `effect_id1` = new.`effect_id1`, `effect_id2` = new.`effect_id2`, `effect_id3` = new.`effect_id3`, `effect_id4` = new.`effect_id4`, `max_usage` = new.`max_usage`, `max_durability` = new.`max_durability`, `damage_min` = new.`damage_min`, `damage_max` = new.`damage_max`, `defense` = new.`defense`, `mastery_id` = new.`mastery_id`, `sex_restriction` = new.`sex_restriction`, `faction_restriction` = new.`faction_restriction`, `sell_price` = new.`sell_price`, `buy_price` = new.`buy_price`;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.battle_axe.name', 'enUS', 'Battle-Axe'),
	('item.rapier.name', 'enUS', 'Rapier')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
