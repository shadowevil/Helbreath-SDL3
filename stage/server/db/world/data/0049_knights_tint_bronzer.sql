-- release: 0.2.0-alpha
-- content sha256: 49524c2e60d3547da05663a2ad6935a792785a88d1eb9afde901a138287b68f8
-- content sha256 (name form): f73bf06ecb56c8072a1b7d62eb387b5f8623308321081af5cf74eaa684e77e4a
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- The Knights tint leans about 5% further toward bronze (user, 2026-10-12): 5% of the way from the silvery bronze
-- toward bronze (205, 127, 50). appearance_colors usage 6, id 6 moves from (138, 126, 108) to (141, 126, 105).
-- Items 52-54 and 59 keep color_id 6.
UPDATE `appearance_colors` SET `red` = 141, `green` = 126, `blue` = 105 WHERE `usage` = 6 AND `id` = 6;
