-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING as 0116: the model's new tables change the hash; a later no-op migration states it)
-- HB-0661 (user, 2026-10-19): the first Cooking recipes. All level 1 (required_skill 1) at a cooking station, 2 s a
-- craft (cook_ms 2000), full skill gain: one raw fish (items 136-145) -> the cooked fish of the same type (146-155),
-- recipes 1-10 in the forge order: walleye, crucian carp, sardines, red carp, tench, golden carp, blue sea bream,
-- salmon, red sea bream, gray mullet. Recipe 11 (user: "Raw meat => Meat"): raw meat (135) -> the existing cooked
-- Meat (item 10, `meat`), same settings. Items 135-155 are published by 0117_cooking_items.sql, which runs first;
-- recipe_inputs / recipe_outputs are real foreign keys to items. Re-running converges: every row is merged by its key.

INSERT INTO `recipes` (`id`, `internal_name`, `profession_id`, `required_skill`, `station_type`, `cook_ms`, `skill_gain_percent`) VALUES
	(1, 'cook_walleye', 2, 1, 1, 2000, 100),
	(2, 'cook_crucian_carp', 2, 1, 1, 2000, 100),
	(3, 'cook_sardines', 2, 1, 1, 2000, 100),
	(4, 'cook_red_carp', 2, 1, 1, 2000, 100),
	(5, 'cook_tench', 2, 1, 1, 2000, 100),
	(6, 'cook_golden_carp', 2, 1, 1, 2000, 100),
	(7, 'cook_blue_sea_bream', 2, 1, 1, 2000, 100),
	(8, 'cook_salmon', 2, 1, 1, 2000, 100),
	(9, 'cook_red_sea_bream', 2, 1, 1, 2000, 100),
	(10, 'cook_gray_mullet', 2, 1, 1, 2000, 100),
	(11, 'cook_meat', 2, 1, 1, 2000, 100) AS new
ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`, `profession_id` = new.`profession_id`,
	`required_skill` = new.`required_skill`, `station_type` = new.`station_type`, `cook_ms` = new.`cook_ms`,
	`skill_gain_percent` = new.`skill_gain_percent`;

INSERT INTO `recipe_inputs` (`recipe_id`, `item_id`, `qty`) VALUES
	(1, 136, 1),
	(2, 137, 1),
	(3, 138, 1),
	(4, 139, 1),
	(5, 140, 1),
	(6, 141, 1),
	(7, 142, 1),
	(8, 143, 1),
	(9, 144, 1),
	(10, 145, 1),
	(11, 135, 1) AS new
ON DUPLICATE KEY UPDATE `qty` = new.`qty`;

INSERT INTO `recipe_outputs` (`recipe_id`, `item_id`, `qty`) VALUES
	(1, 146, 1),
	(2, 147, 1),
	(3, 148, 1),
	(4, 149, 1),
	(5, 150, 1),
	(6, 151, 1),
	(7, 152, 1),
	(8, 153, 1),
	(9, 154, 1),
	(10, 155, 1),
	(11, 10, 1) AS new
ON DUPLICATE KEY UPDATE `qty` = new.`qty`;
