-- release: 0.2.0-alpha
-- content sha256: 5097d4d72346aaed7b4be4c1534ab73bbceb0f1c9652f124df9570a6b099c59d
-- content sha256 (name form): e3d1896e84f178c4f21520e213fff74a8553c1da24a2049c930087c13f12f78b
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- The Knights tint takes a silvery bronze (user, 2026-10-12): the bronze reference read too dark and brown on armour.
-- appearance_colors usage 6, id 6 moves from (131, 99, 72) to (138, 126, 108). Items 52-54 and 59 keep color_id 6.
UPDATE `appearance_colors` SET `red` = 138, `green` = 126, `blue` = 108 WHERE `usage` = 6 AND `id` = 6;
