-- release: 0.3.0-alpha
-- HB-0501: the Enemy Kill Token, a currency item (item_type 4) stacking without limit (max_stack -1) like gold, earned by
-- defeating enemies of your faction. Every other column copies gold (item 1), as gold stands after 0053: mastery -1,
-- no equip, no faction, sell 0, not for sale (-1). display_id 374.
INSERT INTO `items` (`id`, `item_name`, `display_id`, `recolor`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `sell_price`, `buy_price`) VALUES
	(68, 'enemy_kill_token', 374, 0, 0, 0, 0, 4, 0, 0, 0, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, -1)
AS new ON DUPLICATE KEY UPDATE `item_name` = new.`item_name`, `display_id` = new.`display_id`, `recolor` = new.`recolor`, `color_id` = new.`color_id`, `equip_position` = new.`equip_position`, `material_type` = new.`material_type`, `item_type` = new.`item_type`, `item_sub_type` = new.`item_sub_type`, `ammo_sub_type` = new.`ammo_sub_type`, `is_equippable` = new.`is_equippable`, `max_stack` = new.`max_stack`, `effect_id1` = new.`effect_id1`, `effect_id2` = new.`effect_id2`, `effect_id3` = new.`effect_id3`, `effect_id4` = new.`effect_id4`, `max_usage` = new.`max_usage`, `max_durability` = new.`max_durability`, `damage_min` = new.`damage_min`, `damage_max` = new.`damage_max`, `defense` = new.`defense`, `mastery_id` = new.`mastery_id`, `sex_restriction` = new.`sex_restriction`, `faction_restriction` = new.`faction_restriction`, `sell_price` = new.`sell_price`, `buy_price` = new.`buy_price`;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.enemy_kill_token.description', 'enUS', 'A token earned by defeating enemies of your faction.'),
	('item.enemy_kill_token.name', 'enUS', 'Enemy Kill Token')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
