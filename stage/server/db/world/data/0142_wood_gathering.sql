-- release: 0.4.0-alpha
-- HB-0750: Wood Gathering, the second gathering profession after Mining. Strike a tree with a Hatchet and a Log
-- drops. Adds: profession 4 (copies Mining's numbers), Tom's trainer offering, the Tree Log (194) and Wood Plank (195)
-- items, the Log drop table 29, one resource rule per tree gameobject (category 1), the Hatchet's profession link,
-- and the English names. New magic values: items.item_sub_type 36 = log, 37 = plank; professions.id 4 = wood_gathering.
-- Both items are the Forge's ready proposals (working/forge/data/item/items/0194.json, 0195.json): both link to profession 4.
-- Display ids 422 / 423 are the Tree Log and Wood Plank art packed in items.hba.
-- Re-running converges: every row upserts by its key, the rules are generated from the tree gameobjects.
INSERT INTO `professions` (`id`, `internal_name`, `kind`, `skill_max`, `top_step_cost`, `learn_cost_gold`) VALUES
	(4, 'wood_gathering', 1, 400, 2500, 1000)
AS new ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`, `kind` = new.`kind`, `skill_max` = new.`skill_max`, `top_step_cost` = new.`top_step_cost`, `learn_cost_gold` = new.`learn_cost_gold`;
INSERT INTO `npc_offerings` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order`) VALUES
	(4112, 59, 9, NULL, NULL, NULL, 4, 3)
AS new ON DUPLICATE KEY UPDATE `creature_id` = new.`creature_id`, `kind` = new.`kind`, `profession_id` = new.`profession_id`, `sort_order` = new.`sort_order`;
INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `profession_id`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`) VALUES
	(194, 'tree_log', 422, 0, 0, 0, 2, 6, 36, 0, 4, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1),
	(195, 'wood_plank', 423, 0, 0, 0, 2, 6, 37, 0, 4, 0, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 30, 1)
AS new ON DUPLICATE KEY UPDATE `item_name` = new.`item_name`, `display_id` = new.`display_id`, `material_type` = new.`material_type`, `item_type` = new.`item_type`, `item_sub_type` = new.`item_sub_type`, `profession_id` = new.`profession_id`, `max_stack` = new.`max_stack`, `value` = new.`value`;
UPDATE `items` SET `profession_id` = 4 WHERE `id` = 5 AND `item_name` = 'hatchet';
INSERT INTO `drop_tables` (`id`, `name`, `rolls`) VALUES
	(29, 'wood_gathering_log', 1)
AS new ON DUPLICATE KEY UPDATE `name` = new.`name`, `rolls` = new.`rolls`;
INSERT INTO `drop_table_entries` (`id`, `drop_table_id`, `item_id`, `always_drops`, `weight`, `qty_min`, `qty_max`) VALUES
	(178, 29, 194, 1, 1, 1, 1)
AS new ON DUPLICATE KEY UPDATE `drop_table_id` = new.`drop_table_id`, `item_id` = new.`item_id`, `always_drops` = new.`always_drops`, `weight` = new.`weight`, `qty_min` = new.`qty_min`, `qty_max` = new.`qty_max`;
INSERT INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`)
	SELECT * FROM (SELECT `id` AS `gameobject_id`, 4 AS `profession_id`, 1 AS `required_item_type`, 15 AS `required_item_sub_type`, 1 AS `required_skill`, 6 AS `hits_to_deplete`, 29 AS `drop_table_id`, 1000 AS `drop_chance_at_requirement_permille`, 1000 AS `drop_chance_at_max_permille` FROM `gameobjects` WHERE `category` = 1) AS new
ON DUPLICATE KEY UPDATE `profession_id` = new.`profession_id`, `required_item_type` = new.`required_item_type`, `required_item_sub_type` = new.`required_item_sub_type`, `required_skill` = new.`required_skill`, `hits_to_deplete` = new.`hits_to_deplete`, `drop_table_id` = new.`drop_table_id`, `drop_chance_at_requirement_permille` = new.`drop_chance_at_requirement_permille`, `drop_chance_at_max_permille` = new.`drop_chance_at_max_permille`;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('profession.wood_gathering.name', 'enUS', 'Wood Gathering'),
	('profession.wood_gathering.description', 'enUS', 'Strike trees with a hatchet to gather logs.'),
	('item.tree_log.name', 'enUS', 'Tree Log'),
	('item.tree_log.description', 'enUS', 'A length of freshly cut timber.'),
	('item.wood_plank.name', 'enUS', 'Wood Plank'),
	('item.wood_plank.description', 'enUS', 'Sawn boards, ready for building.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
