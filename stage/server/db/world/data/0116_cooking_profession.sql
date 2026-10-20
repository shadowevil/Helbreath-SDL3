-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one; PENDING because the model gains tables and a column, which changes the hash
-- and the file cannot know it before a server builds the model - a later no-op migration states it, the 0028 /
-- 0100 / 0113 precedent)
-- HB-0661 (user, 2026-10-19): Cooking, a secondary profession. The tables are the model's (professions.kind,
-- recipes, recipe_inputs, recipe_outputs); this seeds:
--   professions.kind: 1 primary, 2 secondary. Mining (1) is primary; the schema pass fills every existing row with 1,
--     the statement below states it.
--   professions 2 cooking: kind 2, skill_max 100, top_step_cost 10000 (the weapon mastery curve, user 2026-10-19: secondary skills run 0-100), learn_cost_gold 250 (every
--     secondary profession costs 250, user 2026-10-19); enUS name profession.cooking.name.
--   npc_offerings 4110: Marta (creature 53, the general shop keeper) trains Cooking, kind 9 profession_trainer, after
--     her shop (4101, sort_order 1), as Tom's Mining offering 4109.
-- The recipes are seeded by 0118_cooking_recipes.sql (they point at the fish items the Item Forge publishes).
-- Re-running converges: every row is merged by its key.

UPDATE `professions` SET `kind` = 1 WHERE `id` = 1 AND `internal_name` = 'mining';

INSERT INTO `professions` (`id`, `internal_name`, `kind`, `skill_max`, `top_step_cost`, `learn_cost_gold`) VALUES
	(2, 'cooking', 2, 100, 10000, 250) AS new
ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`, `kind` = new.`kind`, `skill_max` = new.`skill_max`,
	`top_step_cost` = new.`top_step_cost`, `learn_cost_gold` = new.`learn_cost_gold`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('profession.cooking.name', 'enUS', 'Cooking') AS new
ON DUPLICATE KEY UPDATE `text` = new.`text`;

INSERT INTO `npc_offerings` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order`) VALUES
	(4110, 53, 9, NULL, NULL, NULL, 2, 2) AS new
ON DUPLICATE KEY UPDATE `creature_id` = new.`creature_id`, `kind` = new.`kind`, `profession_id` = new.`profession_id`,
	`sort_order` = new.`sort_order`;
