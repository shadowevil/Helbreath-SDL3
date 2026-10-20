-- release: 0.4.0-alpha
-- content sha256: 51d4287d1eee86175d83395969a6dac1a31fa3ee109f9ef27fecae95831d2438
-- content sha256 (name form): 6fb5aed46491120c14665a5d234c5a18879e6992e4f0f4de5143f5cd91c0d0d3
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0645 (user, 2026-10-19): attackable gameobjects, starting with minable ore rocks, and Professions - a gathering
-- skill learned at a trainer, NOT a mastery. The tables are the model's (world_model.cpp); this seeds them:
--   professions 1 mining: skill_max 400, top_step_cost 2500 (a quarter of a weapon mastery's 10000, user ruling),
--     learn_cost_gold 1000; its enUS name profession.mining.name.
--   items 14 pick_axe: profession_id 1, the mining tool.
--   npc_offerings 4109: Tom (creature 59, the Smithy) trains Mining, kind 9 profession_trainer, after his shop.
--   gameobjects 1033-1037: the five rocks, category 5 resource, display ids 1033-1037 from the client bake (1033
--     sparse-vein rock, 1034 dense-vein rock, 1035 pink crystal cluster, 1036 blue crystal, 1037 plain dark rock).
--     A catalog id equals its display id here: both are the next free number, not a mapping.
--   gameobject_footprints: each rock blocks its anchor tile (art about 2x2 tiles, anchored bottom-centre).
--   gameobject_resource_rules: every rock is mined with mining, a pick axe (item_type 8 / sub_type 16, item 14's)
--     equipped, from skill 1, depleted after 5 landed strikes - PLACEHOLDER values until gems and ores are made.
--   gameobject_resource_yields: empty on purpose (no drops yet).
--   gameobject_spawn_areas 1 on map 1 `default`: the 10x12 rectangle at (143, 30), just east of the Training
--     Dummy's DEV rectangle (135..141, 34..40) and far from the slime spawns (x 61..130); up to 5 rocks, 1000 ms
--     respawn. Members 1-5: one per rock, weight 1. A TEST seed: it ships with the content (DEV is the only channel
--     stood up); retire it with a later migration when real ore placements land.
-- Rows in auto-numbered tables state explicit ids. Re-running converges: every row is merged by its key.

INSERT INTO `professions` (`id`, `internal_name`, `skill_max`, `top_step_cost`, `learn_cost_gold`) VALUES
	(1, 'mining', 400, 2500, 1000) AS new
ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`, `skill_max` = new.`skill_max`,
	`top_step_cost` = new.`top_step_cost`, `learn_cost_gold` = new.`learn_cost_gold`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('profession.mining.name', 'enUS', 'Mining') AS new
ON DUPLICATE KEY UPDATE `text` = new.`text`;

UPDATE `items` SET `profession_id` = 1 WHERE `id` = 14 AND `item_name` = 'pick_axe';

INSERT INTO `npc_offerings` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order`) VALUES
	(4109, 59, 9, NULL, NULL, NULL, 1, 2) AS new
ON DUPLICATE KEY UPDATE `creature_id` = new.`creature_id`, `kind` = new.`kind`, `profession_id` = new.`profession_id`,
	`sort_order` = new.`sort_order`;

INSERT INTO `gameobjects` (`id`, `display_id`, `category`) VALUES
	(1033, 1033, 5),
	(1034, 1034, 5),
	(1035, 1035, 5),
	(1036, 1036, 5),
	(1037, 1037, 5) AS new
ON DUPLICATE KEY UPDATE `display_id` = new.`display_id`, `category` = new.`category`;

INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) VALUES
	(1033, 0, 0),
	(1034, 0, 0),
	(1035, 0, 0),
	(1036, 0, 0),
	(1037, 0, 0);

INSERT INTO `gameobject_resource_rules`
	(`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`) VALUES
	(1033, 1, 8, 16, 1, 5),
	(1034, 1, 8, 16, 1, 5),
	(1035, 1, 8, 16, 1, 5),
	(1036, 1, 8, 16, 1, 5),
	(1037, 1, 8, 16, 1, 5) AS new
ON DUPLICATE KEY UPDATE `profession_id` = new.`profession_id`, `required_item_type` = new.`required_item_type`,
	`required_item_sub_type` = new.`required_item_sub_type`, `required_skill` = new.`required_skill`,
	`hits_to_deplete` = new.`hits_to_deplete`;

INSERT INTO `gameobject_spawn_areas`
	(`id`, `map_id`, `range_x`, `range_y`, `range_width`, `range_height`, `spawn_limit`, `respawn_delay_ms`, `active`) VALUES
	(1, 1, 143, 30, 10, 12, 5, 1000, 1) AS new
ON DUPLICATE KEY UPDATE `map_id` = new.`map_id`, `range_x` = new.`range_x`, `range_y` = new.`range_y`,
	`range_width` = new.`range_width`, `range_height` = new.`range_height`, `spawn_limit` = new.`spawn_limit`,
	`respawn_delay_ms` = new.`respawn_delay_ms`, `active` = new.`active`;

INSERT INTO `gameobject_spawn_area_members` (`id`, `area_id`, `gameobject_id`, `weight`) VALUES
	(1, 1, 1033, 1),
	(2, 1, 1034, 1),
	(3, 1, 1035, 1),
	(4, 1, 1036, 1),
	(5, 1, 1037, 1) AS new
ON DUPLICATE KEY UPDATE `area_id` = new.`area_id`, `gameobject_id` = new.`gameobject_id`, `weight` = new.`weight`;
