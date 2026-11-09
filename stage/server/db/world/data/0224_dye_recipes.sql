-- release: 0.4.5-alpha
-- HB-0839: every coloured dye is an alchemy discovery. 15 recipes (ids 37-51), profession 6 alchemy, station 2, required_skill 50,
--   learn_mode 3 (found by brewing, like cure poison), 3000 ms, 100 percent gain. Each makes ONE dye from ONE of each flower named
--   (the flowers are items 305-309: white, black, red, green, blue). A single flower converts into its dye; mixes follow the paint
--   rules: red + blue = violet, white lightens, black darkens. The loader drops an alchemy recipe whose input item-id SET equals
--   another's, so all 15 sets are distinct. The colour-clearing dye (131) has no recipe.
-- Sets (R red 307, G green 308, B blue 309, K black 306, W white 305): red R, green G, blue B, black K, gray K+W, pink R+W,
--   crimson_red R+K, violet R+B, indigo B+K, aqua G+B, yellow R+G, gold R+G+K, brown R+G+B, tan R+G+B+W, khaki R+G+W+K.
-- New magic values: none.
INSERT INTO `recipes` (`id`, `internal_name`, `profession_id`, `required_skill`, `station_type`, `learn_mode`, `cook_ms`, `skill_gain_percent`)
SELECT `id`, `internal_name`, `profession_id`, `required_skill`, `station_type`, `learn_mode`, `cook_ms`, `skill_gain_percent` FROM (VALUES
		ROW(37, 'brew_dye_red', 6, 50, 2, 3, 3000, 100),
		ROW(38, 'brew_dye_green', 6, 50, 2, 3, 3000, 100),
		ROW(39, 'brew_dye_blue', 6, 50, 2, 3, 3000, 100),
		ROW(40, 'brew_dye_black', 6, 50, 2, 3, 3000, 100),
		ROW(41, 'brew_dye_gray', 6, 50, 2, 3, 3000, 100),
		ROW(42, 'brew_dye_pink', 6, 50, 2, 3, 3000, 100),
		ROW(43, 'brew_dye_crimson_red', 6, 50, 2, 3, 3000, 100),
		ROW(44, 'brew_dye_violet', 6, 50, 2, 3, 3000, 100),
		ROW(45, 'brew_dye_indigo', 6, 50, 2, 3, 3000, 100),
		ROW(46, 'brew_dye_aqua', 6, 50, 2, 3, 3000, 100),
		ROW(47, 'brew_dye_yellow', 6, 50, 2, 3, 3000, 100),
		ROW(48, 'brew_dye_gold', 6, 50, 2, 3, 3000, 100),
		ROW(49, 'brew_dye_brown', 6, 50, 2, 3, 3000, 100),
		ROW(50, 'brew_dye_tan', 6, 50, 2, 3, 3000, 100),
		ROW(51, 'brew_dye_khaki', 6, 50, 2, 3, 3000, 100)
) AS `new` (`id`, `internal_name`, `profession_id`, `required_skill`, `station_type`, `learn_mode`, `cook_ms`, `skill_gain_percent`)
WHERE NOT EXISTS (SELECT 1 FROM `recipes` AS `o` WHERE `o`.`id` <=> `new`.`id` AND `o`.`internal_name` <=> `new`.`internal_name`);
INSERT INTO `recipe_inputs` (`recipe_id`, `item_id`, `qty`) VALUES
	(37, 307, 1),
	(38, 308, 1),
	(39, 309, 1),
	(40, 306, 1),
	(41, 306, 1),
	(41, 305, 1),
	(42, 307, 1),
	(42, 305, 1),
	(43, 307, 1),
	(43, 306, 1),
	(44, 307, 1),
	(44, 309, 1),
	(45, 309, 1),
	(45, 306, 1),
	(46, 308, 1),
	(46, 309, 1),
	(47, 307, 1),
	(47, 308, 1),
	(48, 307, 1),
	(48, 308, 1),
	(48, 306, 1),
	(49, 307, 1),
	(49, 308, 1),
	(49, 309, 1),
	(50, 307, 1),
	(50, 308, 1),
	(50, 309, 1),
	(50, 305, 1),
	(51, 307, 1),
	(51, 308, 1),
	(51, 305, 1),
	(51, 306, 1)
AS new ON DUPLICATE KEY UPDATE `qty` = new.`qty`;
INSERT INTO `recipe_outputs` (`recipe_id`, `item_id`, `qty`) VALUES
	(37, 129, 1),
	(38, 120, 1),
	(39, 125, 1),
	(40, 130, 1),
	(41, 121, 1),
	(42, 123, 1),
	(43, 119, 1),
	(44, 124, 1),
	(45, 116, 1),
	(46, 122, 1),
	(47, 128, 1),
	(48, 118, 1),
	(49, 117, 1),
	(50, 126, 1),
	(51, 127, 1)
AS new ON DUPLICATE KEY UPDATE `qty` = new.`qty`;
-- Dye value rule (user, 2026-11-09): a crafted item's authored value = floor(0.75 x the sum of its inputs' value x qty), so the shop's
--   sell formula applies on top. Each flower is worth 5: one flower 3, two 7, three 11, four 15.
UPDATE `items` SET `value` = 3 WHERE `id` IN (120, 125, 129, 130) AND `value` <> 3;
UPDATE `items` SET `value` = 7 WHERE `id` IN (116, 119, 121, 122, 123, 124, 128) AND `value` <> 7;
UPDATE `items` SET `value` = 11 WHERE `id` IN (117, 118) AND `value` <> 11;
UPDATE `items` SET `value` = 15 WHERE `id` IN (126, 127) AND `value` <> 15;
