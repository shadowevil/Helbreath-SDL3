-- release: 0.3.0-alpha
-- HB-0524 (user, Item Forge item 70 marked ready): the Recall Scroll. Reading it casts Recall (spells 56) on the
-- reader. New codes in shared/game/item.h: item_sub_type 32 scroll, material_type 9 paper, item_effect 10
-- cast_on_self (on_item_use; value_min = the spell id cast on the user). item_effects 48 cast_recall: kind 10,
-- trigger 1, value_min = value_max = 56 (a fixed value), cooldown 1000 ms. The kind's
-- description carries {spell}, which the client fills from value_min. Item 70: consumable, one use, no stack, not for sale, sells for nothing.
INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `cooldown_ms`) VALUES
	(48, 'cast_recall', 10, 1, 56, 56, 1000)
AS new ON DUPLICATE KEY UPDATE `effect_name` = new.`effect_name`, `kind` = new.`kind`, `trigger_type` = new.`trigger_type`,
`value_min` = new.`value_min`, `value_max` = new.`value_max`, `cooldown_ms` = new.`cooldown_ms`;
INSERT INTO `items` (`id`, `item_name`, `display_id`, `recolor`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `sell_price`, `buy_price`) VALUES
	(70, 'recall_scroll', 31, 0, 0, 0, 9, 3, 32, 0, 0, 1, 48, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, -1)
AS new ON DUPLICATE KEY UPDATE `item_name` = new.`item_name`, `display_id` = new.`display_id`, `recolor` = new.`recolor`, `color_id` = new.`color_id`, `equip_position` = new.`equip_position`, `material_type` = new.`material_type`, `item_type` = new.`item_type`, `item_sub_type` = new.`item_sub_type`, `ammo_sub_type` = new.`ammo_sub_type`, `is_equippable` = new.`is_equippable`, `max_stack` = new.`max_stack`, `effect_id1` = new.`effect_id1`, `effect_id2` = new.`effect_id2`, `effect_id3` = new.`effect_id3`, `effect_id4` = new.`effect_id4`, `max_usage` = new.`max_usage`, `max_durability` = new.`max_durability`, `damage_min` = new.`damage_min`, `damage_max` = new.`damage_max`, `defense` = new.`defense`, `mastery_id` = new.`mastery_id`, `sex_restriction` = new.`sex_restriction`, `faction_restriction` = new.`faction_restriction`, `sell_price` = new.`sell_price`, `buy_price` = new.`buy_price`;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('effect.cast_on_self.description', 'enUS', 'Casts {spell} on you.'),
	('item.recall_scroll.description', 'enUS', 'Recalls you to your home town or beginner zone.'),
	('item.recall_scroll.name', 'enUS', 'Recall Scroll')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
