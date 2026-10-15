-- release: 0.3.1-alpha
-- content sha256: PENDING
-- HB-0569: the 1999 item colours return as signed Add/Subtract offsets (appearance_colors.blend_mode 0), beside the
-- luminance recolour (blend_mode 1) that skin, hair, underwear and the authored potion tints keep. The column and its
-- checks are in the model; the column defaults to 1, so every row that predates it (live, or inserted by the 0076
-- baseline) is a recolour row: skin, hair, underwear (usages 1-3) and the potion tints (usage 6 ids 1-4). Every row
-- written here states its mode. Offsets are the 1999 tables
-- (Client/Game.cpp:702-729, 565 pixel values) minus the neutral (100,100,100): d = (v >> s) - (neutral >> s), s = 3 for
-- R/B and 2 for G; R/B = round(d * 255 / 31), G = round(d * 255 / 63).
--   usage 5 weapon colours 1..9 (the 1999 m_wWR table), usage 4 armour colours 1..15 (m_wR, ids 1-15; id 10 is Blue).
--   Weapon 10 Gold is what 1999 meant: line 711 sets Gold (135,104,30) into m_wWR[10]'s slot but assigns the armour
--   arrays (m_wR[10]) by mistake, so the weapon never got it; authored here as the intended colour.
--   usage 6 (item): the Dark Knights charcoal (6,5) becomes armour Black and the Knights bronze (6,6) armour Gold.
INSERT INTO `appearance_colors` (`usage`, `id`, `blend_mode`, `red`, `green`, `blue`) VALUES
	(5, 1, 0, -33, -32, -16),
	(5, 2, 0, -33, -32, -16),
	(5, 3, 0, -33, -32, -16),
	(5, 4, 0, -33, 0, -33),
	(5, 5, 0, 33, -12, -90),
	(5, 6, 0, -58, -49, 8),
	(5, 7, 0, 49, 45, 49),
	(5, 8, 0, 25, 0, 25),
	(5, 9, 0, -25, -93, -90),
	(5, 10, 0, 33, 4, -74),
	(4, 1, 0, -58, -61, 0),
	(4, 2, 0, -25, -24, -41),
	(4, 3, 0, 33, 4, -74),
	(4, 4, 0, 25, -85, -99),
	(4, 5, 0, -90, -40, -90),
	(4, 6, 0, -58, -61, -58),
	(4, 7, 0, -58, -24, -16),
	(4, 8, 0, 25, -49, -8),
	(4, 9, 0, -8, -40, -8),
	(4, 10, 0, -99, -69, -41),
	(4, 11, 0, 8, -12, -33),
	(4, 12, 0, -8, -12, -49),
	(4, 13, 0, -16, -16, -90),
	(4, 14, 0, -25, -93, -90),
	(4, 15, 0, -49, -53, -49)
AS new ON DUPLICATE KEY UPDATE `blend_mode` = new.`blend_mode`, `red` = new.`red`, `green` = new.`green`, `blue` = new.`blue`;
UPDATE `appearance_colors` SET `blend_mode` = 0, `red` = -49, `green` = -53, `blue` = -49 WHERE `usage` = 6 AND `id` = 5;
UPDATE `appearance_colors` SET `blend_mode` = 0, `red` = 33, `green` = 4, `blue` = -74 WHERE `usage` = 6 AND `id` = 6;
