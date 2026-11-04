-- release: 0.4.5-alpha
-- HB-0840: the affix tints become the 1999 attribute colours (user, 2026-11-03: "Ancient is supposed to be purple"). 0190
--   pointed affixes.color_id at usage 6 ids 22-28, the 0094 dye-POTION luminance hues (blend_mode 1), not item colours.
--   An affix copy's colour resolves in usage 6 (item), like the dyes, which 0093 copied from usage 4 into usage 6 ids 7-21;
--   the 1999 weapon colours live only in usage 5, so they are copied here the same way.
-- Magic values:
--   appearance_colors usage 6 (item) ids 38-47 = the 1999 weapon colours 1-10 (usage 5 ids 1-10, 0078), copied as
--   Add/Subtract offsets (blend_mode 0) with 0078's offsets, 10 Gold included as 0078 authored it. Usage 6 ends at 37
--   (0184's berserk orange) before this file.
--   affixes.color_id by the 1999 server map (HGServer/Game.cpp:41963-41978, attribute (m_dwAttribute & 0xF00000) >> 20
--   -> m_cItemColor, a weapon colour index): critical (attr 1) -> weapon 5 = 42; poisonous (attr 2) -> weapon 4 = 41;
--   agile (attr 5) -> weapon 1 = 38; sharp (attr 7) -> weapon 6 = 43; strong (attr 8) -> weapon 3 = 40; ancient (attr 9)
--   -> weapon 8 = 45 (purple, 25, 0, 25); mana_save (mana-save weapon attr 10) -> weapon 5 = 42. accuracy, evasion and
--   absorption had no 1999 colour and stay 0 (untinted).
-- Each UPDATE is guarded on 0190's value, so a colour tuned live since is left alone and a re-run changes nothing.

INSERT INTO `appearance_colors` (`usage`, `id`, `blend_mode`, `red`, `green`, `blue`) VALUES
	(6, 38, 0, -33, -32, -16),
	(6, 39, 0, -33, -32, -16),
	(6, 40, 0, -33, -32, -16),
	(6, 41, 0, -33, 0, -33),
	(6, 42, 0, 33, -12, -90),
	(6, 43, 0, -58, -49, 8),
	(6, 44, 0, 49, 45, 49),
	(6, 45, 0, 25, 0, 25),
	(6, 46, 0, -25, -93, -90),
	(6, 47, 0, 33, 4, -74)
AS new ON DUPLICATE KEY UPDATE `blend_mode` = new.`blend_mode`, `red` = new.`red`, `green` = new.`green`, `blue` = new.`blue`;
UPDATE `affixes` SET `color_id` = 43 WHERE `id` = 1 AND `color_id` = 0;
UPDATE `affixes` SET `color_id` = 45 WHERE `id` = 2 AND `color_id` = 24;
UPDATE `affixes` SET `color_id` = 41 WHERE `id` = 3 AND `color_id` = 26;
UPDATE `affixes` SET `color_id` = 42 WHERE `id` = 4 AND `color_id` = 25;
UPDATE `affixes` SET `color_id` = 38 WHERE `id` = 5 AND `color_id` = 28;
UPDATE `affixes` SET `color_id` = 42 WHERE `id` = 6 AND `color_id` = 22;
UPDATE `affixes` SET `color_id` = 40 WHERE `id` = 7 AND `color_id` = 27;
