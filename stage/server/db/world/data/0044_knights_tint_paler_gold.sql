-- release: 0.2.0-alpha
-- content sha256: a026290c13f160a9949989ec282d96d4f1bd4207eaf7b94d7040407ff096fdf7
-- content sha256 (name form): 8061dc5199524ea94727edd83b6abaea19e65a82938d337130d4b8fad415b787
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- The Knights tint is lightened to a paler gold (user, 2026-10-12): 0043's burnished gold made about 15% darker, then paler.
-- appearance_colors usage 6, id 6 moves from (185, 150, 70) to (160, 138, 90). Items 52-54 and 59 keep color_id 6.
UPDATE `appearance_colors` SET `red` = 160, `green` = 138, `blue` = 90 WHERE `usage` = 6 AND `id` = 6;
