-- release: 0.4.0-alpha
-- phase: before_schema
-- content sha256: a395c4653103542c2c9c1b80c453cccf271a956c4fdb4303a314eb7e921d084e
-- content sha256 (name form): bf59e931ff1d8023c1e03a9124282e7d7b160de335559ce3a8511ca6a6dfce13
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0644 (user, 2026-10-19): at character creation every stat ranges 10-14, with 10 points to spend or a preset
-- chosen with a button; "10 should be a given/set by the server and not able to be lower than that ever". The
-- archetype_presets stat columns now hold the creation points ALLOCATED above the base 10 (never stored, the server
-- adds it): each 0..4 and a row's points summing to 10, both CHECKs in the model. This converts the rows to the
-- user-approved allocations BEFORE the schema pass adds those CHECKs (the old full stats, up to 16, would fail them):
--   warrior STR 4 VIT 3 DEX 3; mage INT 4 MAG 4 VIT 2; archer AGI 4 DEX 4 VIT 2; support SPI 4 INT 4 VIT 2;
--   battlemage STR 4 VIT 3 INT 3; every other stat 0.
-- It follows the 0110 baseline because Schemata runs only the newest baseline and what follows it; on a fresh schema
-- it is recorded without running and 0110 already states these rows.
-- Re-running converges: every UPDATE states the whole row by id and code.

UPDATE `archetype_presets` SET `strength` = 4, `vitality` = 3, `dexterity` = 3, `intelligence` = 0, `magic` = 0, `spirit` = 0, `agility` = 0
WHERE `id` = 1 AND `code` = 'warrior';

UPDATE `archetype_presets` SET `strength` = 0, `vitality` = 2, `dexterity` = 0, `intelligence` = 4, `magic` = 4, `spirit` = 0, `agility` = 0
WHERE `id` = 2 AND `code` = 'mage';

UPDATE `archetype_presets` SET `strength` = 0, `vitality` = 2, `dexterity` = 4, `intelligence` = 0, `magic` = 0, `spirit` = 0, `agility` = 4
WHERE `id` = 3 AND `code` = 'archer';

UPDATE `archetype_presets` SET `strength` = 0, `vitality` = 2, `dexterity` = 0, `intelligence` = 4, `magic` = 0, `spirit` = 4, `agility` = 0
WHERE `id` = 4 AND `code` = 'support';

UPDATE `archetype_presets` SET `strength` = 4, `vitality` = 3, `dexterity` = 0, `intelligence` = 3, `magic` = 0, `spirit` = 0, `agility` = 0
WHERE `id` = 5 AND `code` = 'battlemage';
