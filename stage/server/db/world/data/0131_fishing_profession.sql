-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one; PENDING because the hash is only known once the file has been proven on a
-- copy, and an applied file is never edited - the next file states it, the 0129 / 0130 precedent)
-- HB-0715 (user, 2026-10-21/22): Fishing, a secondary profession, as Cooking (0116). This seeds:
--   professions 3 fishing: kind 2 secondary, skill_max 100, top_step_cost 10000, learn_cost_gold 250 (every secondary
--     profession costs 250); enUS name profession.fishing.name.
--   items 13 fishing_pole (item_type 8 tool, sub 25): profession_id 3, the fishing tool, as the pick axe's 1 (0112).
--   npc_offerings 4111: Marta (creature 53) trains Fishing, kind 9 profession_trainer, after her shop (4101, sort 1) and
--     Cooking (4110, sort 2), so sort_order 3 (user, 2026-10-22: Fishing is trained by the Cooking trainer).
-- OPEN: no shop row for the fishing pole yet; who sells it is the user's decision.
-- Re-running converges: every row is merged by its key.

INSERT INTO `professions` (`id`, `internal_name`, `kind`, `skill_max`, `top_step_cost`, `learn_cost_gold`) VALUES
	(3, 'fishing', 2, 100, 10000, 250) AS new
ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`, `kind` = new.`kind`, `skill_max` = new.`skill_max`,
	`top_step_cost` = new.`top_step_cost`, `learn_cost_gold` = new.`learn_cost_gold`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('profession.fishing.name', 'enUS', 'Fishing') AS new
ON DUPLICATE KEY UPDATE `text` = new.`text`;

UPDATE `items` SET `profession_id` = 3 WHERE `id` = 13 AND `item_name` = 'fishing_pole';

INSERT INTO `npc_offerings` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order`) VALUES
	(4111, 53, 9, NULL, NULL, NULL, 3, 3) AS new
ON DUPLICATE KEY UPDATE `creature_id` = new.`creature_id`, `kind` = new.`kind`, `profession_id` = new.`profession_id`,
	`sort_order` = new.`sort_order`;
