-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash and the model gains two columns; a later no-op migration states it)
-- HB-0662 (user, 2026-10-19): gems from mining. The model adds gameobject_resource_rules.drop_chance_at_requirement_permille
-- and drop_chance_at_max_permille (default 0 = never rolls, so every existing row already satisfies their CHECKs and
-- needs no held-back form). This file is DATA only:
--   items 157-186: 30 gems, 6 gems x 5 ranks. id = 157 + 5*gem + rank, display 392 + 5*gem + rank; gem order Ruby,
--     Emerald, Diamond, Topaz, Sapphire, Amethyst; rank order Crude, Chipped, plain, Flawless, Perfect. item_type 6
--     resource, item_sub_type 34 gem, stack 25, value 10 (placeholder), sellable, material 0, profession_id 1 (mining).
--     Rocks drop only the Crude rank; the rest comes from a future Jeweler profession. Item Forge drafts 157-186 match.
--   gameobjects 1039-1062: 24 gem rocks, tier-major (T2 x 6 gems, T3, T4, T5). Each copies its uncoloured tier rock's
--     (1033 T2, 1034 T3, 1035 T4, 1036 T5) display_id, no_see_through, category, footprint and resource rule
--     (profession, tool, hits). The gem colour is a runtime mask tint, not baked art (user ruling). Rocks have no use
--     rules. 1037 (T1) stays uncoloured with drop table NULL.
--   gameobjects.color_id (new, nullable, NULL/0 = untinted): an appearance_colors usage 7 (object) id. Six rows, ids
--     1 ruby, 2 emerald, 3 diamond, 4 topaz, 5 sapphire, 6 amethyst. blend mode 1 (luminance), RGB tuned by the
--     client agent against the approved hue-remap rock references.
--     Each gem rock carries its gem's color_id; the tier rocks 1033-1037 stay untinted.
--   required_skill per tier: T1 1, T2 85, T3 200, T4 325, T5 400 (the five original rocks included).
--   gem chance (permille, at required_skill -> at 400): T2 20 -> 50, T3 50 -> 125, T4 100 -> 250, T5 500 flat.
--   drop_tables 1-6, one Crude gem each; the Diamond table (3) holds all six Crude gems at equal weight and serves the
--     Diamond rocks. Each gem rock points at its gem's table.
--   test spawn area 1: the 24 new rocks join (weight 1); 1033-1036 leave the area (their rows stay). 5 at once, 1 s
--     respawn are unchanged.
--   localization: effect.places_gameobject.description and gameobject.1038.name (Campfire) (HB-0666).
-- Re-running converges: rows upsert by key, copies are INSERT IGNORE.

INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`, `profession_id`) VALUES
	(157, 'crude_ruby', 392, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(158, 'chipped_ruby', 393, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(159, 'ruby', 394, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(160, 'flawless_ruby', 395, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(161, 'perfect_ruby', 396, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(162, 'crude_emerald', 397, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(163, 'chipped_emerald', 398, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(164, 'emerald', 399, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(165, 'flawless_emerald', 400, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(166, 'perfect_emerald', 401, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(167, 'crude_diamond', 402, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(168, 'chipped_diamond', 403, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(169, 'diamond', 404, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(170, 'flawless_diamond', 405, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(171, 'perfect_diamond', 406, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(172, 'crude_topaz', 407, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(173, 'chipped_topaz', 408, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(174, 'topaz', 409, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(175, 'flawless_topaz', 410, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(176, 'perfect_topaz', 411, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(177, 'crude_sapphire', 412, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(178, 'chipped_sapphire', 413, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(179, 'sapphire', 414, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(180, 'flawless_sapphire', 415, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(181, 'perfect_sapphire', 416, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(182, 'crude_amethyst', 417, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(183, 'chipped_amethyst', 418, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(184, 'amethyst', 419, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(185, 'flawless_amethyst', 420, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1),
	(186, 'perfect_amethyst', 421, 0, 0, 0, 0, 6, 34, 0, 0, 25, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 10, 1, 1)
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
	('item.crude_ruby.name', 'enUS', 'Crude Ruby'),
	('item.crude_ruby.description', 'enUS', 'A precious recently mined Ruby.'),
	('item.chipped_ruby.name', 'enUS', 'Chipped Ruby'),
	('item.chipped_ruby.description', 'enUS', 'A roughly cut Ruby.'),
	('item.ruby.name', 'enUS', 'Ruby'),
	('item.ruby.description', 'enUS', 'A cleanly cut Ruby.'),
	('item.flawless_ruby.name', 'enUS', 'Flawless Ruby'),
	('item.flawless_ruby.description', 'enUS', 'A flawless, brilliant Ruby.'),
	('item.perfect_ruby.name', 'enUS', 'Perfect Ruby'),
	('item.perfect_ruby.description', 'enUS', 'A perfect Ruby of rare beauty.'),
	('item.crude_emerald.name', 'enUS', 'Crude Emerald'),
	('item.crude_emerald.description', 'enUS', 'A precious recently mined Emerald.'),
	('item.chipped_emerald.name', 'enUS', 'Chipped Emerald'),
	('item.chipped_emerald.description', 'enUS', 'A roughly cut Emerald.'),
	('item.emerald.name', 'enUS', 'Emerald'),
	('item.emerald.description', 'enUS', 'A cleanly cut Emerald.'),
	('item.flawless_emerald.name', 'enUS', 'Flawless Emerald'),
	('item.flawless_emerald.description', 'enUS', 'A flawless, brilliant Emerald.'),
	('item.perfect_emerald.name', 'enUS', 'Perfect Emerald'),
	('item.perfect_emerald.description', 'enUS', 'A perfect Emerald of rare beauty.'),
	('item.crude_diamond.name', 'enUS', 'Crude Diamond'),
	('item.crude_diamond.description', 'enUS', 'A precious recently mined Diamond.'),
	('item.chipped_diamond.name', 'enUS', 'Chipped Diamond'),
	('item.chipped_diamond.description', 'enUS', 'A roughly cut Diamond.'),
	('item.diamond.name', 'enUS', 'Diamond'),
	('item.diamond.description', 'enUS', 'A cleanly cut Diamond.'),
	('item.flawless_diamond.name', 'enUS', 'Flawless Diamond'),
	('item.flawless_diamond.description', 'enUS', 'A flawless, brilliant Diamond.'),
	('item.perfect_diamond.name', 'enUS', 'Perfect Diamond'),
	('item.perfect_diamond.description', 'enUS', 'A perfect Diamond of rare beauty.'),
	('item.crude_topaz.name', 'enUS', 'Crude Topaz'),
	('item.crude_topaz.description', 'enUS', 'A precious recently mined Topaz.'),
	('item.chipped_topaz.name', 'enUS', 'Chipped Topaz'),
	('item.chipped_topaz.description', 'enUS', 'A roughly cut Topaz.'),
	('item.topaz.name', 'enUS', 'Topaz'),
	('item.topaz.description', 'enUS', 'A cleanly cut Topaz.'),
	('item.flawless_topaz.name', 'enUS', 'Flawless Topaz'),
	('item.flawless_topaz.description', 'enUS', 'A flawless, brilliant Topaz.'),
	('item.perfect_topaz.name', 'enUS', 'Perfect Topaz'),
	('item.perfect_topaz.description', 'enUS', 'A perfect Topaz of rare beauty.'),
	('item.crude_sapphire.name', 'enUS', 'Crude Sapphire'),
	('item.crude_sapphire.description', 'enUS', 'A precious recently mined Sapphire.'),
	('item.chipped_sapphire.name', 'enUS', 'Chipped Sapphire'),
	('item.chipped_sapphire.description', 'enUS', 'A roughly cut Sapphire.'),
	('item.sapphire.name', 'enUS', 'Sapphire'),
	('item.sapphire.description', 'enUS', 'A cleanly cut Sapphire.'),
	('item.flawless_sapphire.name', 'enUS', 'Flawless Sapphire'),
	('item.flawless_sapphire.description', 'enUS', 'A flawless, brilliant Sapphire.'),
	('item.perfect_sapphire.name', 'enUS', 'Perfect Sapphire'),
	('item.perfect_sapphire.description', 'enUS', 'A perfect Sapphire of rare beauty.'),
	('item.crude_amethyst.name', 'enUS', 'Crude Amethyst'),
	('item.crude_amethyst.description', 'enUS', 'A precious recently mined Amethyst.'),
	('item.chipped_amethyst.name', 'enUS', 'Chipped Amethyst'),
	('item.chipped_amethyst.description', 'enUS', 'A roughly cut Amethyst.'),
	('item.amethyst.name', 'enUS', 'Amethyst'),
	('item.amethyst.description', 'enUS', 'A cleanly cut Amethyst.'),
	('item.flawless_amethyst.name', 'enUS', 'Flawless Amethyst'),
	('item.flawless_amethyst.description', 'enUS', 'A flawless, brilliant Amethyst.'),
	('item.perfect_amethyst.name', 'enUS', 'Perfect Amethyst'),
	('item.perfect_amethyst.description', 'enUS', 'A perfect Amethyst of rare beauty.')
AS n ON DUPLICATE KEY UPDATE `text` = n.`text`;

-- object tint colours (usage 7), tuned by the client agent
INSERT INTO `appearance_colors` (`usage`, `id`, `blend_mode`, `red`, `green`, `blue`) VALUES
	(7, 1, 1, 196, 51, 44),
	(7, 2, 1, 45, 194, 74),
	(7, 3, 1, 179, 194, 204),
	(7, 4, 1, 194, 118, 56),
	(7, 5, 1, 51, 42, 192),
	(7, 6, 1, 141, 39, 199)
AS n ON DUPLICATE KEY UPDATE `blend_mode` = n.`blend_mode`, `red` = n.`red`, `green` = n.`green`, `blue` = n.`blue`;

INSERT INTO `drop_tables` (`id`, `name`, `rolls`) VALUES
	(1, 'ruby_rock_gem', 1),
	(2, 'emerald_rock_gem', 1),
	(3, 'diamond_rock_gem', 1),
	(4, 'topaz_rock_gem', 1),
	(5, 'sapphire_rock_gem', 1),
	(6, 'amethyst_rock_gem', 1)
AS n ON DUPLICATE KEY UPDATE `name` = n.`name`, `rolls` = n.`rolls`;

INSERT INTO `drop_table_entries` (`id`, `drop_table_id`, `item_id`, `always_drops`, `weight`, `qty_min`, `qty_max`) VALUES
	(1, 1, 157, 0, 1, 1, 1),
	(2, 2, 162, 0, 1, 1, 1),
	(3, 3, 157, 0, 1, 1, 1),
	(4, 3, 162, 0, 1, 1, 1),
	(5, 3, 167, 0, 1, 1, 1),
	(6, 3, 172, 0, 1, 1, 1),
	(7, 3, 177, 0, 1, 1, 1),
	(8, 3, 182, 0, 1, 1, 1),
	(9, 4, 172, 0, 1, 1, 1),
	(10, 5, 177, 0, 1, 1, 1),
	(11, 6, 182, 0, 1, 1, 1)
AS n ON DUPLICATE KEY UPDATE `drop_table_id` = n.`drop_table_id`, `item_id` = n.`item_id`, `always_drops` = n.`always_drops`, `weight` = n.`weight`, `qty_min` = n.`qty_min`, `qty_max` = n.`qty_max`;

-- 1. the 24 gem rocks, each copying its tier rock (display included)
-- T2 Ruby: gameobject 1039, display of 1033, drop table 1
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1039, `display_id`, 1, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1033;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1039, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1033;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1039, `profession_id`, `required_item_type`, `required_item_sub_type`, 85, `hits_to_deplete`, 1, 20, 50 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1033;
-- T2 Emerald: gameobject 1040, display of 1033, drop table 2
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1040, `display_id`, 2, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1033;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1040, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1033;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1040, `profession_id`, `required_item_type`, `required_item_sub_type`, 85, `hits_to_deplete`, 2, 20, 50 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1033;
-- T2 Diamond: gameobject 1041, display of 1033, drop table 3
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1041, `display_id`, 3, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1033;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1041, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1033;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1041, `profession_id`, `required_item_type`, `required_item_sub_type`, 85, `hits_to_deplete`, 3, 20, 50 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1033;
-- T2 Topaz: gameobject 1042, display of 1033, drop table 4
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1042, `display_id`, 4, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1033;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1042, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1033;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1042, `profession_id`, `required_item_type`, `required_item_sub_type`, 85, `hits_to_deplete`, 4, 20, 50 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1033;
-- T2 Sapphire: gameobject 1043, display of 1033, drop table 5
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1043, `display_id`, 5, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1033;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1043, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1033;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1043, `profession_id`, `required_item_type`, `required_item_sub_type`, 85, `hits_to_deplete`, 5, 20, 50 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1033;
-- T2 Amethyst: gameobject 1044, display of 1033, drop table 6
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1044, `display_id`, 6, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1033;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1044, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1033;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1044, `profession_id`, `required_item_type`, `required_item_sub_type`, 85, `hits_to_deplete`, 6, 20, 50 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1033;
-- T3 Ruby: gameobject 1045, display of 1034, drop table 1
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1045, `display_id`, 1, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1034;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1045, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1034;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1045, `profession_id`, `required_item_type`, `required_item_sub_type`, 200, `hits_to_deplete`, 1, 50, 125 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1034;
-- T3 Emerald: gameobject 1046, display of 1034, drop table 2
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1046, `display_id`, 2, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1034;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1046, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1034;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1046, `profession_id`, `required_item_type`, `required_item_sub_type`, 200, `hits_to_deplete`, 2, 50, 125 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1034;
-- T3 Diamond: gameobject 1047, display of 1034, drop table 3
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1047, `display_id`, 3, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1034;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1047, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1034;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1047, `profession_id`, `required_item_type`, `required_item_sub_type`, 200, `hits_to_deplete`, 3, 50, 125 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1034;
-- T3 Topaz: gameobject 1048, display of 1034, drop table 4
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1048, `display_id`, 4, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1034;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1048, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1034;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1048, `profession_id`, `required_item_type`, `required_item_sub_type`, 200, `hits_to_deplete`, 4, 50, 125 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1034;
-- T3 Sapphire: gameobject 1049, display of 1034, drop table 5
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1049, `display_id`, 5, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1034;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1049, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1034;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1049, `profession_id`, `required_item_type`, `required_item_sub_type`, 200, `hits_to_deplete`, 5, 50, 125 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1034;
-- T3 Amethyst: gameobject 1050, display of 1034, drop table 6
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1050, `display_id`, 6, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1034;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1050, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1034;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1050, `profession_id`, `required_item_type`, `required_item_sub_type`, 200, `hits_to_deplete`, 6, 50, 125 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1034;
-- T4 Ruby: gameobject 1051, display of 1035, drop table 1
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1051, `display_id`, 1, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1035;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1051, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1035;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1051, `profession_id`, `required_item_type`, `required_item_sub_type`, 325, `hits_to_deplete`, 1, 100, 250 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1035;
-- T4 Emerald: gameobject 1052, display of 1035, drop table 2
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1052, `display_id`, 2, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1035;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1052, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1035;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1052, `profession_id`, `required_item_type`, `required_item_sub_type`, 325, `hits_to_deplete`, 2, 100, 250 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1035;
-- T4 Diamond: gameobject 1053, display of 1035, drop table 3
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1053, `display_id`, 3, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1035;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1053, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1035;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1053, `profession_id`, `required_item_type`, `required_item_sub_type`, 325, `hits_to_deplete`, 3, 100, 250 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1035;
-- T4 Topaz: gameobject 1054, display of 1035, drop table 4
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1054, `display_id`, 4, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1035;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1054, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1035;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1054, `profession_id`, `required_item_type`, `required_item_sub_type`, 325, `hits_to_deplete`, 4, 100, 250 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1035;
-- T4 Sapphire: gameobject 1055, display of 1035, drop table 5
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1055, `display_id`, 5, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1035;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1055, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1035;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1055, `profession_id`, `required_item_type`, `required_item_sub_type`, 325, `hits_to_deplete`, 5, 100, 250 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1035;
-- T4 Amethyst: gameobject 1056, display of 1035, drop table 6
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1056, `display_id`, 6, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1035;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1056, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1035;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1056, `profession_id`, `required_item_type`, `required_item_sub_type`, 325, `hits_to_deplete`, 6, 100, 250 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1035;
-- T5 Ruby: gameobject 1057, display of 1036, drop table 1
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1057, `display_id`, 1, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1036;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1057, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1036;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1057, `profession_id`, `required_item_type`, `required_item_sub_type`, 400, `hits_to_deplete`, 1, 500, 500 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1036;
-- T5 Emerald: gameobject 1058, display of 1036, drop table 2
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1058, `display_id`, 2, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1036;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1058, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1036;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1058, `profession_id`, `required_item_type`, `required_item_sub_type`, 400, `hits_to_deplete`, 2, 500, 500 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1036;
-- T5 Diamond: gameobject 1059, display of 1036, drop table 3
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1059, `display_id`, 3, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1036;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1059, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1036;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1059, `profession_id`, `required_item_type`, `required_item_sub_type`, 400, `hits_to_deplete`, 3, 500, 500 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1036;
-- T5 Topaz: gameobject 1060, display of 1036, drop table 4
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1060, `display_id`, 4, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1036;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1060, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1036;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1060, `profession_id`, `required_item_type`, `required_item_sub_type`, 400, `hits_to_deplete`, 4, 500, 500 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1036;
-- T5 Sapphire: gameobject 1061, display of 1036, drop table 5
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1061, `display_id`, 5, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1036;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1061, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1036;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1061, `profession_id`, `required_item_type`, `required_item_sub_type`, 400, `hits_to_deplete`, 5, 500, 500 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1036;
-- T5 Amethyst: gameobject 1062, display of 1036, drop table 6
INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) SELECT 1062, `display_id`, 6, `no_see_through`, `category` FROM `gameobjects` WHERE `id` = 1036;
INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) SELECT 1062, `dx`, `dy` FROM `gameobject_footprints` WHERE `gameobject_id` = 1036;
INSERT IGNORE INTO `gameobject_resource_rules` (`gameobject_id`, `profession_id`, `required_item_type`, `required_item_sub_type`, `required_skill`, `hits_to_deplete`, `drop_table_id`, `drop_chance_at_requirement_permille`, `drop_chance_at_max_permille`) SELECT 1062, `profession_id`, `required_item_type`, `required_item_sub_type`, 400, `hits_to_deplete`, 6, 500, 500 FROM `gameobject_resource_rules` WHERE `gameobject_id` = 1036;

-- 2. required skill per tier on the original rocks
UPDATE `gameobject_resource_rules` SET `required_skill` = 85 WHERE `gameobject_id` = 1033;
UPDATE `gameobject_resource_rules` SET `required_skill` = 200 WHERE `gameobject_id` = 1034;
UPDATE `gameobject_resource_rules` SET `required_skill` = 325 WHERE `gameobject_id` = 1035;
UPDATE `gameobject_resource_rules` SET `required_skill` = 400 WHERE `gameobject_id` = 1036;
UPDATE `gameobject_resource_rules` SET `required_skill` = 1, `drop_table_id` = NULL, `drop_chance_at_requirement_permille` = 0, `drop_chance_at_max_permille` = 0 WHERE `gameobject_id` = 1037;

-- 3. test spawn area 1: 1033-1036 leave, the 24 join
DELETE FROM `gameobject_spawn_area_members` WHERE `area_id` = 1 AND `gameobject_id` IN (1033, 1034, 1035, 1036);
INSERT INTO `gameobject_spawn_area_members` (`id`, `area_id`, `gameobject_id`, `weight`) VALUES
	(6, 1, 1039, 1),
	(7, 1, 1040, 1),
	(8, 1, 1041, 1),
	(9, 1, 1042, 1),
	(10, 1, 1043, 1),
	(11, 1, 1044, 1),
	(12, 1, 1045, 1),
	(13, 1, 1046, 1),
	(14, 1, 1047, 1),
	(15, 1, 1048, 1),
	(16, 1, 1049, 1),
	(17, 1, 1050, 1),
	(18, 1, 1051, 1),
	(19, 1, 1052, 1),
	(20, 1, 1053, 1),
	(21, 1, 1054, 1),
	(22, 1, 1055, 1),
	(23, 1, 1056, 1),
	(24, 1, 1057, 1),
	(25, 1, 1058, 1),
	(26, 1, 1059, 1),
	(27, 1, 1060, 1),
	(28, 1, 1061, 1),
	(29, 1, 1062, 1)
AS n ON DUPLICATE KEY UPDATE `area_id` = n.`area_id`, `gameobject_id` = n.`gameobject_id`, `weight` = n.`weight`;

-- 4. localization (HB-0666): the place-gameobject effect text and the campfire's name
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('effect.places_gameobject.description', 'enUS', 'Sets up a {gameobject}.'),
	('gameobject.1038.name', 'enUS', 'Campfire')
AS n ON DUPLICATE KEY UPDATE `text` = n.`text`;
