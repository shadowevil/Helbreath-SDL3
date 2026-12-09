-- release: 0.4.5-alpha
-- content sha256: e1bfe40e6fb7494e154c639993158e1a5e6df1d88f7fa913e7f9ae605b3ddc2e
-- dev-62-wings: three trial cosmetic wing items, Nightbrand Wings, Ossuary Wings and Seraph Wings (items 310-312, display
--   ids 459-461, free in the client's items.json). Each is a cape-slot piece (equip_position 12, item_type 5, item_sub_type 8,
--   material 4, as items.id 18 Aresden Cape) that carries nothing: defense 0, no effects, no affix store, not dyable, no
--   faction or requirement. Cosmetic only; they enter the game through GM /createitem alone: no drop, shop or recipe row
--   refers to them. value 0 with is_sellable 0 (the 0069 rule for a worthless item), so no shop buys them. max_durability
--   500 as the cape, so the equipped piece wears like one; mastery_id -1 (none), as every armour piece.
-- New magic values: none (every value is an existing items enum; equip_position 12 is the back slot).
-- Ids measured free on 2026-12-08 (highest item id is 309). Collision guard: a plain INSERT of rows whose key + identity is
--   not already present; another row on one of our ids is NOT overwritten (the duplicate-key error stops the boot). Names
--   and descriptions upsert by their key.

INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`)
SELECT `id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable` FROM (VALUES
		ROW(310, 'nightbrand_wings', 459, 0, 0, 12, 4, 5, 8, 0, NULL, 1, 1, 0, 0, 0, 0, 0, 500, 0, 0, 0, -1, 0, 0, 0, 0, 0, 0, 0),
		ROW(311, 'ossuary_wings', 460, 0, 0, 12, 4, 5, 8, 0, NULL, 1, 1, 0, 0, 0, 0, 0, 500, 0, 0, 0, -1, 0, 0, 0, 0, 0, 0, 0),
		ROW(312, 'seraph_wings', 461, 0, 0, 12, 4, 5, 8, 0, NULL, 1, 1, 0, 0, 0, 0, 0, 500, 0, 0, 0, -1, 0, 0, 0, 0, 0, 0, 0)
) AS `new` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`)
WHERE NOT EXISTS (SELECT 1 FROM `items` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`item_name` <=> `new`.`item_name` AND `o`.`display_id` <=> `new`.`display_id`);

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.nightbrand_wings.name', 'enUS', 'Nightbrand Wings'),
	('item.nightbrand_wings.description', 'enUS', 'Dark wings worn across the back. They add no strength, only a shadow.'),
	('item.ossuary_wings.name', 'enUS', 'Ossuary Wings'),
	('item.ossuary_wings.description', 'enUS', 'Wings of pale bone worn across the back. They add no strength, only a chill.'),
	('item.seraph_wings.name', 'enUS', 'Seraph Wings'),
	('item.seraph_wings.description', 'enUS', 'Radiant wings worn across the back. They add no strength, only a glow.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
