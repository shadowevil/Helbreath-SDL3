-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it)
-- HB-0674 (user, 2026-10-19: "we should make sure that the old non raw/cooked versions are gone"; "Meat becomes
-- Cooked Meat"; "cooked fish aren't edible - by default they should give slightly less than meat food when consumed").
-- Part 1 of the retirement of the plain fish items 11 `walleye` and 12 `red_carp` (replacements: 136 `raw_walleye`,
-- 139 `raw_red_carp`, which reuse displays 41 / 42). The DELETE of items 11 and 12 is world 0124, a LATER boot: the
-- players' rows point at them through foreign keys with NO ACTION (player_items.item_id, X1), and the world schema
-- is ensured before player in every boot, so player 0006 and gamedata 0003 (which repoint those rows to 136 / 139)
-- must run first, exactly as player 0004 preceded world 0089 for Frostmourne (HB-0592).
-- Checked on DEV before writing: items 11 and 12 are referenced by no world row at all - not drop_table_entries,
-- gameobject_use_rules, item_sets, recipe_inputs / recipe_outputs (recipes 1 and 4 already read 136 / 139),
-- shop_items, shop_item_costs, spell_outcomes, spells or starter_items - so there is nothing to repoint in world.
--   1. Item 10 `meat` is renamed `cooked_meat`, enUS name "Cooked Meat" (its description said "raw meat", which
--      raw meat, item 135, now is). Its id is unchanged, so recipe 11 `cook_meat` (raw meat -> item 10), shop row
--      110 and the Create Food outcome still point at it. Localization keys item.meat.* become item.cooked_meat.*.
--   2. Cooked fish 146-155 become edible: item_type 3 (consumable; sub type 7 food and material 8 fish stay) and
--      each takes effect_id1 = the new item_effects row 72 `satiate_hunger_fish`: kind 2 (hunger), trigger 1,
--      cooldown 1000 ms, 8-16, slightly under Cooked Meat's row 2 (10-20). One shared row, since the ten fish
--      give the same amount. Raw fish and raw meat stay non-edible resources (item_type 6).
-- Re-running converges: every statement is keyed by id or key.

-- 1. Meat -> Cooked Meat
UPDATE `items` SET `item_name` = 'cooked_meat' WHERE `id` = 10;

DELETE FROM `localization` WHERE `key` = 'item.meat.name';
DELETE FROM `localization` WHERE `key` = 'item.meat.description';

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.cooked_meat.name', 'enUS', 'Cooked Meat'),
	('item.cooked_meat.description', 'enUS', 'A hunk of meat cooked over a fire.')
AS n ON DUPLICATE KEY UPDATE `text` = n.`text`;

-- 2. cooked fish are food
INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `spell_id`, `pet_id`, `pet_tier`, `color_id`, `gameobject_id`, `lifetime_seconds`, `value_min`, `value_max`, `cooldown_ms`, `mana_cost`) VALUES
	(72, 'satiate_hunger_fish', 2, 1, NULL, NULL, NULL, NULL, NULL, NULL, 8, 16, 1000, 0)
AS n ON DUPLICATE KEY UPDATE `effect_name` = n.`effect_name`, `kind` = n.`kind`, `trigger_type` = n.`trigger_type`,
	`spell_id` = n.`spell_id`, `pet_id` = n.`pet_id`, `pet_tier` = n.`pet_tier`, `color_id` = n.`color_id`,
	`gameobject_id` = n.`gameobject_id`, `lifetime_seconds` = n.`lifetime_seconds`, `value_min` = n.`value_min`,
	`value_max` = n.`value_max`, `cooldown_ms` = n.`cooldown_ms`, `mana_cost` = n.`mana_cost`;

UPDATE `items` SET `item_type` = 3, `effect_id1` = 72 WHERE `id` BETWEEN 146 AND 155;
