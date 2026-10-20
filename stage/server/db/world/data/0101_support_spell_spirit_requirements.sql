-- release: 0.4.0-alpha
-- content sha256: 387257d47829103db77fa1cf427cc73460fb1b3d5a41ae4527d4f4cb775aeef4
-- content sha256 (name form): c749c0521b2233bcb3c0294eb9a7661bd1e0ac329dab40336bbbae442ecca7f6
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0632 (user, 2026-10-18): support spells pay their tier in SPI. Each support spell's required_spirit becomes its
-- old required_int and required_int is halved, rounded down (kept as computed, even at 10 or below); Heal and Create
-- Food are included. Resurrection: SPI 200, INT 50. Damage and utility spells stay INT-only.
-- The five protections move from category 2 (defensive) to 0 (support): they are ally buffs like the rest of the
-- support set, and nothing reads 2. Only 1 (offensive) gates server behaviour, and no offensive row changes.
-- Absolute values, keyed by spell_name, so a second run changes nothing.
UPDATE `spells` SET `required_int` = 6, `required_spirit` = 12 WHERE `spell_name` = 'heal';
UPDATE `spells` SET `required_int` = 6, `required_spirit` = 12 WHERE `spell_name` = 'create_food';
UPDATE `spells` SET `required_int` = 11, `required_spirit` = 22 WHERE `spell_name` = 'stamina_recovery';
UPDATE `spells` SET `required_int` = 13, `required_spirit` = 26, `category` = 0 WHERE `spell_name` = 'defense_shield';
UPDATE `spells` SET `required_int` = 10, `required_spirit` = 20, `category` = 0 WHERE `spell_name` = 'arrow_protection';
UPDATE `spells` SET `required_int` = 15, `required_spirit` = 30 WHERE `spell_name` = 'great_heal';
UPDATE `spells` SET `required_int` = 16, `required_spirit` = 32 WHERE `spell_name` = 'great_stamina_recovery';
UPDATE `spells` SET `required_int` = 17, `required_spirit` = 35 WHERE `spell_name` = 'cure';
UPDATE `spells` SET `required_int` = 18, `required_spirit` = 36, `category` = 0 WHERE `spell_name` = 'magic_protection';
UPDATE `spells` SET `required_int` = 23, `required_spirit` = 46, `category` = 0 WHERE `spell_name` = 'greater_defense_shield';
UPDATE `spells` SET `required_int` = 29, `required_spirit` = 59 WHERE `spell_name` = 'berserk';
UPDATE `spells` SET `required_int` = 50, `required_spirit` = 200 WHERE `spell_name` = 'resurrection';
UPDATE `spells` SET `required_int` = 56, `required_spirit` = 112, `category` = 0 WHERE `spell_name` = 'absolute_magic_protection';
