-- release: 0.2.0-alpha
-- content sha256: 57915b593d5819ce30002465e9e863285d90afc2f6a1c271e76eb7695ed042ac
-- content sha256 (name form): 6964921bbf3691be5e38a0672b5fa3ad20cfc7f895bd6dce9c291d2e187e6a32
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- The Knights tint is matched to a bronze reference image (user, 2026-10-12): the reference's average armour colour.
-- appearance_colors usage 6, id 6 moves from (160, 138, 90) to (131, 99, 72). Items 52-54 and 59 keep color_id 6.
UPDATE `appearance_colors` SET `red` = 131, `green` = 99, `blue` = 72 WHERE `usage` = 6 AND `id` = 6;
