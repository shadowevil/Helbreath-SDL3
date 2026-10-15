-- release: 0.3.1-alpha
-- content sha256: d52251ef3c893ad7760a51df9473c4d90dff0bd66e7f0aca475dbb401c2660e2
-- content sha256 (name form): d79b0160f93ee18f32f50cb4980c0f9fa122122fe5d28b2915be3052ec5fa366
-- HB-0597 fix: every dye potion showed the default pink. 0093 gave items 116-130 color_id = usage 6 ids 7-21, the
-- Add/Subtract (blend_mode 0) armour rows, which only shift the potion art's own pink. Potions tint through
-- luminance rows (blend_mode 1, a target hue, like usage 6 ids 1-4), so each dye gets one here.
--   appearance_colors usage 6 ids 22-36: one luminance row per dye, in 0093's order. Hue = the dye's armour colour,
--     ids 7-21's offset on a mid-grey base (128,128,128), pushed brighter or more saturated so it reads on a potion.
--   items 116-130 color_id -> 22-36. Dye (Clear), 131, keeps 0.
--   item_effects 51-65 stay on ids 7-21: dyeing gear keeps the Add/Subtract look.
-- Re-running converges: the rows upsert and the UPDATEs restate the mapping.

INSERT INTO `appearance_colors` (`usage`, `id`, `blend_mode`, `red`, `green`, `blue`) VALUES
	(6, 22, 1, 75, 70, 170),
	(6, 23, 1, 130, 85, 45),
	(6, 24, 1, 215, 170, 50),
	(6, 25, 1, 190, 55, 35),
	(6, 26, 1, 50, 130, 50),
	(6, 27, 1, 128, 125, 128),
	(6, 28, 1, 70, 160, 175),
	(6, 29, 1, 220, 110, 170),
	(6, 30, 1, 150, 90, 170),
	(6, 31, 1, 40, 80, 170),
	(6, 32, 1, 190, 160, 120),
	(6, 33, 1, 160, 155, 95),
	(6, 34, 1, 200, 200, 50),
	(6, 35, 1, 150, 30, 35),
	(6, 36, 1, 35, 33, 35)
AS new ON DUPLICATE KEY UPDATE `blend_mode` = new.`blend_mode`, `red` = new.`red`, `green` = new.`green`, `blue` = new.`blue`;

UPDATE `items` SET `color_id` = `id` - 94 WHERE `id` BETWEEN 116 AND 130;
