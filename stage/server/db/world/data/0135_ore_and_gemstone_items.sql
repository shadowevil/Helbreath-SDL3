-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it, as 0133 -> 0134 did)
-- Ore and gemstone item types (branch dev-31-ore-types, user 2026-10-22). This file is DATA only:
--   1. the 30 gems (items 157-186, item_sub_type 34, added by 0121 at material 0) become material_type 11
--      (gemstone). The UPDATE is guarded by id AND item_sub_type, so a re-run changes nothing.
--   2. seven ore items 187-193, exactly as authored in the Item Forge drafts (working/forge/data/item/items/
--      0187.json - 0193.json): item_type 6 resource, item_sub_type 35 ore (Crystal 34 gem), material_type 10
--      coal / 1 metal / 11 gemstone (Crystal), stack 100, sellable, no mastery (-1), no profession (NULL).
--      id | item_name | display | material | sub type | value
--      187 coal_ore    110  10  35   50
--      188 silver_ore  111   1  35  200
--      189 iron_ore    112   1  35  100
--      190 gold_ore    109   1  35  300
--      191 crystal     113  11  34  300
--      192 bronze_ore  165   1  35  160
--      193 mithril_ore 166   1  35   50
--      item_name is the draft name in snake_case (the 0121 rule); the English name lives in localization.
--   3. localization item.<item_name>.name (enUS), seven rows, as 0121 did for the gems.
-- Re-running converges: the items upsert by id, the localization upserts by key.

UPDATE `items` SET `material_type` = 11 WHERE `id` BETWEEN 157 AND 186 AND `item_sub_type` = 34;

INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`, `profession_id`) VALUES
	(187, 'coal_ore', 110, 0, 0, 0, 10, 6, 35, 0, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 50, 1, NULL),
	(188, 'silver_ore', 111, 0, 0, 0, 1, 6, 35, 0, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 200, 1, NULL),
	(189, 'iron_ore', 112, 0, 0, 0, 1, 6, 35, 0, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 100, 1, NULL),
	(190, 'gold_ore', 109, 0, 0, 0, 1, 6, 35, 0, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 300, 1, NULL),
	(191, 'crystal', 113, 0, 0, 0, 11, 6, 34, 0, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 300, 1, NULL),
	(192, 'bronze_ore', 165, 0, 0, 0, 1, 6, 35, 0, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 160, 1, NULL),
	(193, 'mithril_ore', 166, 0, 0, 0, 1, 6, 35, 0, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 50, 1, NULL)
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
	`is_sellable` = n.`is_sellable`,
	`profession_id` = n.`profession_id`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.coal_ore.name', 'enUS', 'Coal Ore'),
	('item.silver_ore.name', 'enUS', 'Silver Ore'),
	('item.iron_ore.name', 'enUS', 'Iron Ore'),
	('item.gold_ore.name', 'enUS', 'Gold Ore'),
	('item.crystal.name', 'enUS', 'Crystal'),
	('item.bronze_ore.name', 'enUS', 'Bronze Ore'),
	('item.mithril_ore.name', 'enUS', 'Mithril Ore')
AS n ON DUPLICATE KEY UPDATE `text` = n.`text`;
