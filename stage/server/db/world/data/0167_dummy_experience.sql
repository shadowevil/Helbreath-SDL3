-- release: 0.4.5-alpha
-- HB-0785: the training dummies' experience. gen_creature_tier_migration.py skips dummies (EXCLUDED_NAMES), so 0166 left
--   them at 8-22 and 15-22. User ruling: a dummy beats the giant ant (10-22), and an attack dummy beats a dummy.
-- Each UPDATE is keyed by id and guarded on internal_name. Re-running converges (fixed values).

UPDATE `creatures` SET `experience_min` = 13, `experience_max` = 28 WHERE `id` = 7 AND `internal_name` = 'dummy';
UPDATE `creatures` SET `experience_min` = 16, `experience_max` = 34 WHERE `id` = 8 AND `internal_name` = 'attack_dummy';
