-- release: 0.3.1-alpha
-- content sha256: 5e3732e706837ce8ef8077c98193b6e64de3f6d65673b73f57df3fb5135991e4
-- content sha256 (name form): 42168f75bfc2b21862c15d663b8014c52cf37961e16a949e0f6c12ae8dba0e62
-- HB-0597: dyes. A Dye recolours a dyeable item (items.is_dyable 1) the player holds: player_items.color_id becomes
-- the dye's colour, and Dye (Clear) sets it back to 0, the item's normal colour.
--   is_dyable: 1 on every wearable (equip_position > 0) except hero gear (item_name LIKE '%hero%'), the Santa Costume
--     (body_suit, sub-type 26), necklaces and rings (neck 6, finger 14); 0 on everything else.
--   appearance_colors usage 6 (item) ids 7-21: the 15 armour colours (usage 4 ids 1-15, 0078) copied as Add/Subtract
--     rows, so a dye's effect value, its own color_id tint and the target's player_items.color_id are one usage 6 id.
--     Named by look: Item2.cfg 361-363 call 2/3/4 Crimson-Red/Brown/Gold, but row 2 draws brown, 3 gold, 4 crimson.
--   item_effects 51-66: kind 11 dye_item (on_item_use; value_min = value_max = the usage 6 id, 0 for Clear).
--   items 116-131 (115 was Frostmourne, retired, not reused): the 1999 Item2.cfg 360-374 dyes plus Clear, display 373,
--     consumable potion (3/3), glass, one use, sellable, value 100 as 1999's price; 16 marta_shop listings at 100 gold.
-- Re-running converges: every row upserts and the is_dyable UPDATEs restate the rule.

INSERT INTO `appearance_colors` (`usage`, `id`, `blend_mode`, `red`, `green`, `blue`) VALUES
	(6, 7, 0, -58, -61, 0),
	(6, 8, 0, -25, -24, -41),
	(6, 9, 0, 33, 4, -74),
	(6, 10, 0, 25, -85, -99),
	(6, 11, 0, -90, -40, -90),
	(6, 12, 0, -58, -61, -58),
	(6, 13, 0, -58, -24, -16),
	(6, 14, 0, 25, -49, -8),
	(6, 15, 0, -8, -40, -8),
	(6, 16, 0, -99, -69, -41),
	(6, 17, 0, 8, -12, -33),
	(6, 18, 0, -8, -12, -49),
	(6, 19, 0, -16, -16, -90),
	(6, 20, 0, -25, -93, -90),
	(6, 21, 0, -49, -53, -49)
AS new ON DUPLICATE KEY UPDATE `blend_mode` = new.`blend_mode`, `red` = new.`red`, `green` = new.`green`, `blue` = new.`blue`;

INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `cooldown_ms`) VALUES
	(51, 'dye_indigo', 11, 1, 7, 7, 1000),
	(52, 'dye_brown', 11, 1, 8, 8, 1000),
	(53, 'dye_gold', 11, 1, 9, 9, 1000),
	(54, 'dye_crimson_red', 11, 1, 10, 10, 1000),
	(55, 'dye_green', 11, 1, 11, 11, 1000),
	(56, 'dye_gray', 11, 1, 12, 12, 1000),
	(57, 'dye_aqua', 11, 1, 13, 13, 1000),
	(58, 'dye_pink', 11, 1, 14, 14, 1000),
	(59, 'dye_violet', 11, 1, 15, 15, 1000),
	(60, 'dye_blue', 11, 1, 16, 16, 1000),
	(61, 'dye_tan', 11, 1, 17, 17, 1000),
	(62, 'dye_khaki', 11, 1, 18, 18, 1000),
	(63, 'dye_yellow', 11, 1, 19, 19, 1000),
	(64, 'dye_red', 11, 1, 20, 20, 1000),
	(65, 'dye_black', 11, 1, 21, 21, 1000),
	(66, 'dye_clear', 11, 1, 0, 0, 1000)
AS new ON DUPLICATE KEY UPDATE `effect_name` = new.`effect_name`, `kind` = new.`kind`, `trigger_type` = new.`trigger_type`, `value_min` = new.`value_min`, `value_max` = new.`value_max`, `cooldown_ms` = new.`cooldown_ms`;

INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`) VALUES
	(116, 'dye_indigo', 373, 0, 7, 0, 3, 3, 3, 0, 0, 1, 51, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(117, 'dye_brown', 373, 0, 8, 0, 3, 3, 3, 0, 0, 1, 52, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(118, 'dye_gold', 373, 0, 9, 0, 3, 3, 3, 0, 0, 1, 53, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(119, 'dye_crimson_red', 373, 0, 10, 0, 3, 3, 3, 0, 0, 1, 54, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(120, 'dye_green', 373, 0, 11, 0, 3, 3, 3, 0, 0, 1, 55, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(121, 'dye_gray', 373, 0, 12, 0, 3, 3, 3, 0, 0, 1, 56, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(122, 'dye_aqua', 373, 0, 13, 0, 3, 3, 3, 0, 0, 1, 57, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(123, 'dye_pink', 373, 0, 14, 0, 3, 3, 3, 0, 0, 1, 58, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(124, 'dye_violet', 373, 0, 15, 0, 3, 3, 3, 0, 0, 1, 59, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(125, 'dye_blue', 373, 0, 16, 0, 3, 3, 3, 0, 0, 1, 60, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(126, 'dye_tan', 373, 0, 17, 0, 3, 3, 3, 0, 0, 1, 61, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(127, 'dye_khaki', 373, 0, 18, 0, 3, 3, 3, 0, 0, 1, 62, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(128, 'dye_yellow', 373, 0, 19, 0, 3, 3, 3, 0, 0, 1, 63, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(129, 'dye_red', 373, 0, 20, 0, 3, 3, 3, 0, 0, 1, 64, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(130, 'dye_black', 373, 0, 21, 0, 3, 3, 3, 0, 0, 1, 65, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1),
	(131, 'dye_clear', 373, 0, 0, 0, 3, 3, 3, 0, 0, 1, 66, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1)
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

UPDATE `items` SET `is_dyable` = 0;
UPDATE `items` SET `is_dyable` = 1 WHERE `equip_position` > 0 AND `item_name` NOT LIKE '%hero%' AND `item_sub_type` <> 26
	AND `equip_position` NOT IN (6, 14);

INSERT INTO `shop_items` (`id`, `shop_id`, `item_id`, `sort_order`) VALUES
	(354, 1, 116, 14),
	(355, 1, 117, 15),
	(356, 1, 118, 16),
	(357, 1, 119, 17),
	(358, 1, 120, 18),
	(359, 1, 121, 19),
	(360, 1, 122, 20),
	(361, 1, 123, 21),
	(362, 1, 124, 22),
	(363, 1, 125, 23),
	(364, 1, 126, 24),
	(365, 1, 127, 25),
	(366, 1, 128, 26),
	(367, 1, 129, 27),
	(368, 1, 130, 28),
	(369, 1, 131, 29)
AS new ON DUPLICATE KEY UPDATE `shop_id` = new.`shop_id`, `item_id` = new.`item_id`, `sort_order` = new.`sort_order`;

INSERT INTO `shop_item_costs` (`shop_item_id`, `currency_item_id`, `amount`) VALUES
	(354, 1, 100),
	(355, 1, 100),
	(356, 1, 100),
	(357, 1, 100),
	(358, 1, 100),
	(359, 1, 100),
	(360, 1, 100),
	(361, 1, 100),
	(362, 1, 100),
	(363, 1, 100),
	(364, 1, 100),
	(365, 1, 100),
	(366, 1, 100),
	(367, 1, 100),
	(368, 1, 100),
	(369, 1, 100)
AS new ON DUPLICATE KEY UPDATE `amount` = new.`amount`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('effect.dye_item.description', 'enUS', 'Dyes an item of gear you hold, if it can be dyed.'),
	('item.dye_indigo.name', 'enUS', 'Dye (Indigo)'),
	('item.dye_indigo.description', 'enUS', 'Dyes a piece of gear indigo.'),
	('item.dye_brown.name', 'enUS', 'Dye (Brown)'),
	('item.dye_brown.description', 'enUS', 'Dyes a piece of gear brown.'),
	('item.dye_gold.name', 'enUS', 'Dye (Gold)'),
	('item.dye_gold.description', 'enUS', 'Dyes a piece of gear gold.'),
	('item.dye_crimson_red.name', 'enUS', 'Dye (Crimson Red)'),
	('item.dye_crimson_red.description', 'enUS', 'Dyes a piece of gear crimson red.'),
	('item.dye_green.name', 'enUS', 'Dye (Green)'),
	('item.dye_green.description', 'enUS', 'Dyes a piece of gear green.'),
	('item.dye_gray.name', 'enUS', 'Dye (Gray)'),
	('item.dye_gray.description', 'enUS', 'Dyes a piece of gear gray.'),
	('item.dye_aqua.name', 'enUS', 'Dye (Aqua)'),
	('item.dye_aqua.description', 'enUS', 'Dyes a piece of gear aqua.'),
	('item.dye_pink.name', 'enUS', 'Dye (Pink)'),
	('item.dye_pink.description', 'enUS', 'Dyes a piece of gear pink.'),
	('item.dye_violet.name', 'enUS', 'Dye (Violet)'),
	('item.dye_violet.description', 'enUS', 'Dyes a piece of gear violet.'),
	('item.dye_blue.name', 'enUS', 'Dye (Blue)'),
	('item.dye_blue.description', 'enUS', 'Dyes a piece of gear blue.'),
	('item.dye_tan.name', 'enUS', 'Dye (Tan)'),
	('item.dye_tan.description', 'enUS', 'Dyes a piece of gear tan.'),
	('item.dye_khaki.name', 'enUS', 'Dye (Khaki)'),
	('item.dye_khaki.description', 'enUS', 'Dyes a piece of gear khaki.'),
	('item.dye_yellow.name', 'enUS', 'Dye (Yellow)'),
	('item.dye_yellow.description', 'enUS', 'Dyes a piece of gear yellow.'),
	('item.dye_red.name', 'enUS', 'Dye (Red)'),
	('item.dye_red.description', 'enUS', 'Dyes a piece of gear red.'),
	('item.dye_black.name', 'enUS', 'Dye (Black)'),
	('item.dye_black.description', 'enUS', 'Dyes a piece of gear black.'),
	('item.dye_clear.name', 'enUS', 'Dye (Clear)'),
	('item.dye_clear.description', 'enUS', 'Restores a dyed piece of gear to its normal colour.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
