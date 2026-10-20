-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it)
-- HB-0662 / HB-0669 (user, 2026-10-19: "only the tier 2-4 need coloring. The Tier 5 will have a chance to drop all gems
-- with the % chance"). 0121 added six tinted Tier 5 rocks (1057-1062); Tier 5 is now the single untinted rock 1036.
--   1. The six tinted T5 rocks leave spawn area 1 and are deleted. Nothing referenced them: no gameobject_spawns,
--      item_effects or hb_player.placed_gameobjects row (checked on DEV), and their only members were removed first.
--      Their resource rules and footprints go with them (ON DELETE CASCADE).
--   2. Rock 1036 (T5): untinted (color_id NULL), required skill 400, gem chance 500 -> 500 permille, and a NEW drop
--      table 7 `t5_rock_gem` holding all six Crude gems at equal weight (its own table, so it may diverge from the
--      Diamond rocks' table 3). It rejoins spawn area 1 at weight 1.
--   3. Six localization rows the server lang-key checker found missing: profession.mining.description,
--      profession.cooking.description, and the name and description of the two visual-only aura statuses
--      (status_effects 19 poisonous_aura, 20 berserk_aura).
-- Re-running converges: every row upserts by key and the deletes are by key.

-- 1. retire the six tinted T5 rocks
DELETE FROM `gameobject_spawn_area_members` WHERE `area_id` = 1 AND `gameobject_id` BETWEEN 1057 AND 1062;
DELETE FROM `gameobjects` WHERE `id` BETWEEN 1057 AND 1062;

-- 2. T5 is the single untinted rock 1036
INSERT INTO `drop_tables` (`id`, `name`, `rolls`) VALUES
	(7, 't5_rock_gem', 1)
AS n ON DUPLICATE KEY UPDATE `name` = n.`name`, `rolls` = n.`rolls`;

INSERT INTO `drop_table_entries` (`id`, `drop_table_id`, `item_id`, `always_drops`, `weight`, `qty_min`, `qty_max`) VALUES
	(12, 7, 157, 0, 1, 1, 1),
	(13, 7, 162, 0, 1, 1, 1),
	(14, 7, 167, 0, 1, 1, 1),
	(15, 7, 172, 0, 1, 1, 1),
	(16, 7, 177, 0, 1, 1, 1),
	(17, 7, 182, 0, 1, 1, 1)
AS n ON DUPLICATE KEY UPDATE `drop_table_id` = n.`drop_table_id`, `item_id` = n.`item_id`, `always_drops` = n.`always_drops`, `weight` = n.`weight`, `qty_min` = n.`qty_min`, `qty_max` = n.`qty_max`;

UPDATE `gameobjects` SET `color_id` = NULL WHERE `id` = 1036;

UPDATE `gameobject_resource_rules` SET `required_skill` = 400, `drop_table_id` = 7,
	`drop_chance_at_requirement_permille` = 500, `drop_chance_at_max_permille` = 500
	WHERE `gameobject_id` = 1036;

INSERT INTO `gameobject_spawn_area_members` (`id`, `area_id`, `gameobject_id`, `weight`) VALUES
	(30, 1, 1036, 1)
AS n ON DUPLICATE KEY UPDATE `area_id` = n.`area_id`, `gameobject_id` = n.`gameobject_id`, `weight` = n.`weight`;

-- 3. localization
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('profession.mining.description', 'enUS', 'Strike rocks with a pick axe to gather gems and ore.'),
	('profession.cooking.description', 'enUS', 'Cook raw food at a fire.'),
	('status_effect.poisonous_aura.name', 'enUS', 'Poisonous Aura'),
	('status_effect.poisonous_aura.description', 'enUS', 'A cloud of poisonous puffs hangs around the body. It is only for show.'),
	('status_effect.berserk_aura.name', 'enUS', 'Berserk Aura'),
	('status_effect.berserk_aura.description', 'enUS', 'The red glow of Berserk without its effects. It is only for show.')
AS n ON DUPLICATE KEY UPDATE `text` = n.`text`;
