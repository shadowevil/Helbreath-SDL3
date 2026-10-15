-- release: 0.3.1-alpha
-- content sha256: 8ee3d81e091aed082ad7c3b202a3b32aa107af3afb510b4474cbb9d1df152a3b
-- content sha256 (name form): 671d03c96f962bf8a88390ea6e311785af467a035bcead14b73de639cd33b85a
-- HB-0585: follows 0083 (HB-0584) with the user's decisions of 2026-10-15. Values and the per-item source line,
-- confidence and reasoning are in working/.claude-working/pm/forge/hb0585_values.json, built with this file.
--   * Every older item (ids 2-70) with a 1999 namesake takes its 1999 GameConfigs Item*.cfg values by 0083's
--     mapping: value = |price|; damage_min/max = small/medium dice X+Z / X*Y+Z (weapons, bows, wands);
--     defense = the defense entry's first value; max_durability = max lifespan (only items that already wear).
--     Where 1999 has several variants the lowest is taken (user rule). Gold (1), the faction and combatant
--     capes, the cure poison potion, the angel pendants and the kill token have no namesake and are untouched.
--   * 96 Dark Knight Master Sword = 95 +20% damage and value.
--   * The wand MS number is MANA SAVE (item_effects kind 4 mana_save, value_min = percent off a spell's mana
--     cost, applied on cast). Five tiers plus the Dark Mage pair:
--       15  Magic Wand (MS0)             dice 2-8, no save (renamed)
--       114 Magic Wand (MS10)            dice 2-8, save 10 (effect 5); new, 15's fields, 1999 MS10 price/lifespan
--       97  Advanced Magic Wand (MS10)   dice 2-9, save 10 (effect 5); renamed
--       112 Advanced Magic Wand (MS20)   dice 2-10, save 20 (effect 6); new, 97's fields, 1999 MS20 price/lifespan
--       113 Advanced Magic Wand (MS30)   dice 2-11, save 30 (effect 7); new, 1999 MS30-LLF price/lifespan
--       98  Dark Mage Magic Wand         save 28 (1999 MS28, new effect 49)
--       99  Dark Mage Master Wand        98's dice, value 7200 (98 +20%), save 34 (28 x 1.2, new effect 50)
--     Advanced damage rule: the basic max (8) +5/+10/+15% would round to 8/9/9, so each Advanced step adds at
--     least one more max point than the tier below - 9, 10, 11 - and the min stays 2. Listings 351-353 at
--     gandalf_wizard_goods: 353 Magic Wand (MS10) after MS0, then the Advanced three.
--   * Buy prices follow the 1999 shop lists (CONTENTS/contents1.txt, contents2.txt) where they differ from
--     Item.cfg: Wizard Hat (106) 12000 and Wizard Cap (107) 8000. Every gold listing of a changed item costs
--     its new value (the knight shops' hero gear included).
--   * shops.buy_rate stays 1000: the 1999 half-price buy-back (HGServer Game.cpp:31084 and 31262-31283) waits on
--     the server, which refuses any rate but 1000 at boot (HB-0564: the rate never reaches the client).
-- Re-running converges: UPDATEs set fixed values, items and names upsert, listings 351-353 are re-added.

INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `cooldown_ms`) VALUES
	(49, 'mana_save_28', 4, 2, 28, 28, 0),
	(50, 'mana_save_34', 4, 2, 34, 34, 0)
AS n ON DUPLICATE KEY UPDATE
	`effect_name` = n.`effect_name`,
	`kind` = n.`kind`,
	`trigger_type` = n.`trigger_type`,
	`value_min` = n.`value_min`,
	`value_max` = n.`value_max`,
	`cooldown_ms` = n.`cooldown_ms`;

UPDATE `items` SET `value` = 25, `max_durability` = 300 WHERE `id` = 2;
UPDATE `items` SET `value` = 50, `damage_min` = 1, `damage_max` = 6, `max_durability` = 500 WHERE `id` = 3;
UPDATE `items` SET `value` = 180, `damage_min` = 1, `damage_max` = 9, `max_durability` = 800 WHERE `id` = 4;
UPDATE `items` SET `value` = 100, `damage_min` = 1, `damage_max` = 6, `max_durability` = 500 WHERE `id` = 5;
UPDATE `items` SET `value` = 100, `damage_min` = 1, `damage_max` = 6, `max_durability` = 500 WHERE `id` = 6;
UPDATE `items` SET `value` = 100, `defense` = 8, `max_durability` = 300 WHERE `id` = 8;
UPDATE `items` SET `value` = 5 WHERE `id` = 9;
UPDATE `items` SET `value` = 10 WHERE `id` = 10;
UPDATE `items` SET `value` = 30 WHERE `id` = 11;
UPDATE `items` SET `value` = 1200 WHERE `id` = 12;
UPDATE `items` SET `max_durability` = 200 WHERE `id` = 13;
UPDATE `items` SET `value` = 500, `damage_min` = 2, `damage_max` = 8, `max_durability` = 1000 WHERE `id` = 14;
UPDATE `items` SET `damage_min` = 2, `damage_max` = 8, `max_durability` = 1200 WHERE `id` = 15;
UPDATE `items` SET `value` = 2250 WHERE `id` = 16;
UPDATE `items` SET `value` = 700 WHERE `id` = 17;
UPDATE `items` SET `value` = 1000, `defense` = 2, `max_durability` = 300 WHERE `id` = 20;
UPDATE `items` SET `value` = 16000, `defense` = 18, `max_durability` = 2500 WHERE `id` = 21;
UPDATE `items` SET `value` = 16000, `defense` = 18, `max_durability` = 2500 WHERE `id` = 22;
UPDATE `items` SET `value` = 12000, `defense` = 12, `max_durability` = 1500 WHERE `id` = 23;
UPDATE `items` SET `value` = 12000, `defense` = 12, `max_durability` = 1500 WHERE `id` = 24;
UPDATE `items` SET `value` = 40000, `defense` = 45, `max_durability` = 5000 WHERE `id` = 25;
UPDATE `items` SET `value` = 40000, `defense` = 45, `max_durability` = 5000 WHERE `id` = 26;
UPDATE `items` SET `value` = 30000, `defense` = 20, `max_durability` = 4000 WHERE `id` = 27;
UPDATE `items` SET `value` = 30000, `defense` = 20, `max_durability` = 4000 WHERE `id` = 28;
UPDATE `items` SET `value` = 14000, `defense` = 15, `max_durability` = 2000 WHERE `id` = 29;
UPDATE `items` SET `value` = 14000, `defense` = 15, `max_durability` = 2000 WHERE `id` = 30;
UPDATE `items` SET `value` = 22000, `defense` = 18, `max_durability` = 3000 WHERE `id` = 31;
UPDATE `items` SET `value` = 22000, `defense` = 18, `max_durability` = 3000 WHERE `id` = 32;
UPDATE `items` SET `value` = 2000, `defense` = 2, `max_durability` = 300 WHERE `id` = 33;
UPDATE `items` SET `value` = 2000, `defense` = 2, `max_durability` = 300 WHERE `id` = 34;
UPDATE `items` SET `value` = 20, `max_durability` = 300 WHERE `id` = 36;
UPDATE `items` SET `value` = 100, `defense` = 1, `max_durability` = 300 WHERE `id` = 37;
UPDATE `items` SET `value` = 20, `defense` = 1, `max_durability` = 300 WHERE `id` = 38;
UPDATE `items` SET `value` = 20, `defense` = 1, `max_durability` = 300 WHERE `id` = 39;
UPDATE `items` SET `value` = 6000, `damage_min` = 3, `damage_max` = 21, `max_durability` = 2000 WHERE `id` = 40;
UPDATE `items` SET `value` = 10 WHERE `id` = 41;
UPDATE `items` SET `value` = 65 WHERE `id` = 42;
UPDATE `items` SET `value` = 10 WHERE `id` = 43;
UPDATE `items` SET `value` = 65 WHERE `id` = 44;
UPDATE `items` SET `value` = 10 WHERE `id` = 45;
UPDATE `items` SET `value` = 65 WHERE `id` = 46;
UPDATE `items` SET `value` = 18000 WHERE `id` = 48;
UPDATE `items` SET `value` = 1500, `max_durability` = 2000 WHERE `id` = 49;
UPDATE `items` SET `value` = 400, `defense` = 8 WHERE `id` = 50;
UPDATE `items` SET `value` = 4500, `defense` = 37, `max_durability` = 3000 WHERE `id` = 51;
UPDATE `items` SET `value` = 3000, `defense` = 15, `max_durability` = 1100 WHERE `id` = 52;
UPDATE `items` SET `value` = 3500, `max_durability` = 2000 WHERE `id` = 53;
UPDATE `items` SET `value` = 2400, `defense` = 12, `max_durability` = 1000 WHERE `id` = 54;
UPDATE `items` SET `value` = 6000, `defense` = 53, `max_durability` = 30000 WHERE `id` = 55;
UPDATE `items` SET `value` = 3000, `defense` = 21, `max_durability` = 30000 WHERE `id` = 56;
UPDATE `items` SET `value` = 3500, `defense` = 17, `max_durability` = 30000 WHERE `id` = 57;
UPDATE `items` SET `value` = 2400, `defense` = 18, `max_durability` = 30000 WHERE `id` = 58;
UPDATE `items` SET `value` = 6000, `defense` = 40, `max_durability` = 3500 WHERE `id` = 59;
UPDATE `items` SET `value` = 3500, `damage_min` = 3, `damage_max` = 24, `max_durability` = 1500 WHERE `id` = 60;
UPDATE `items` SET `value` = 300, `damage_min` = 1, `damage_max` = 7, `max_durability` = 800 WHERE `id` = 61;
UPDATE `items` SET `value` = 120 WHERE `id` = 70;
UPDATE `items` SET `damage_min` = 5, `damage_max` = 26, `value` = 4440 WHERE `id` = 96;
UPDATE `items` SET `damage_max` = 9, `effect_id1` = 5 WHERE `id` = 97;
UPDATE `items` SET `effect_id1` = 49 WHERE `id` = 98;
UPDATE `items` SET `value` = 7200, `effect_id1` = 50 WHERE `id` = 99;
UPDATE `items` SET `value` = 12000 WHERE `id` = 106;
UPDATE `items` SET `value` = 8000 WHERE `id` = 107;

INSERT INTO `items` (`id`, `item_name`, `display_id`, `recolor`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`) VALUES
	(112, 'advanced_magic_wand_ms20', 92, 0, 0, 8, 2, 1, 12, 0, 1, 1, 6, 0, 0, 0, 0, 3600, 2, 10, 0, 6, 0, 0, 0, 0, 0, 5000, 1),
	(113, 'advanced_magic_wand_ms30', 92, 0, 0, 8, 2, 1, 12, 0, 1, 1, 7, 0, 0, 0, 0, 4800, 2, 11, 0, 6, 0, 0, 0, 0, 0, 10000, 1),
	(114, 'magic_wand_ms10', 91, 0, 0, 8, 2, 1, 12, 0, 1, 1, 5, 0, 0, 0, 0, 2400, 2, 8, 0, 6, 0, 0, 0, 0, 0, 2500, 1)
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
	('item.magic_wand.name', 'enUS', 'Magic Wand (MS0)'),
	('item.magic_wand_ms10.name', 'enUS', 'Magic Wand (MS10)'),
	('item.advanced_magic_wand.name', 'enUS', 'Advanced Magic Wand (MS10)'),
	('item.advanced_magic_wand_ms20.name', 'enUS', 'Advanced Magic Wand (MS20)'),
	('item.advanced_magic_wand_ms30.name', 'enUS', 'Advanced Magic Wand (MS30)')
AS n ON DUPLICATE KEY UPDATE `text` = n.`text`;

DELETE FROM `shop_item_costs` WHERE `shop_item_id` IN (351, 352, 353);
DELETE FROM `shop_items` WHERE `id` IN (351, 352, 353);
INSERT INTO `shop_items` (`id`, `shop_id`, `item_id`, `sort_order`) VALUES
	(351, 3, 112, 3),
	(352, 3, 113, 4),
	(353, 3, 114, 1);
UPDATE `shop_items` SET `sort_order` = 2 WHERE `id` = 350;
INSERT INTO `shop_item_costs` (`shop_item_id`, `currency_item_id`, `amount`) VALUES
	(351, 1, 5000),
	(352, 1, 10000),
	(353, 1, 2500);

UPDATE `shop_item_costs` c JOIN `shop_items` s ON s.`id` = c.`shop_item_id` JOIN `items` i ON i.`id` = s.`item_id`
	SET c.`amount` = i.`value`
	WHERE c.`currency_item_id` = 1 AND s.`item_id` IN (2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 70, 96, 97, 99, 106, 107);
