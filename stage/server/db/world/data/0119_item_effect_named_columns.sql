-- release: 0.4.0-alpha
-- phase: after_columns
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING as 0115: the model gains item_effects columns, which changes the hash; a later no-op migration states it)
-- HB-0665 (user, 2026-10-19): item_effects named its parameters value_min / value_max whatever the kind; now each kind
-- has its own column (the model: spell_id, pet_id, pet_tier, color_id, gameobject_id, lifetime_seconds), set only for
-- its kinds, and value_min / value_max stay for real ranges. This moves the live rows, AFTER the columns exist and
-- BEFORE the model's held-back per-kind CHECKs and foreign keys (phase after_columns):
--   kind 6 summon_pet (ids 12-41): pet_id = value_min, pet_tier = value_max.
--   kind 10 cast_on_self (48), 12 cast_on_attack (69), 13 grants_spell_while_equipped (70): spell_id = value_min.
--   kind 11 dye_item (51-66): color_id = value_min (0 = normal, effect 66).
--   kind 14 places_gameobject: gameobject_id = value_min, lifetime_seconds = value_max (none live yet: 0115 writes the
--     named columns itself and runs after this file).
-- Then value_min / value_max are zeroed for those kinds. Each UPDATE is guarded by its named column being NULL, so a
-- re-run changes nothing. It follows the 0110 baseline: see the note in 0115 / the PM report on the baseline's item_effects rows.

UPDATE `item_effects` SET `pet_id` = `value_min`, `pet_tier` = `value_max`, `value_min` = 0, `value_max` = 0
WHERE `kind` = 6 AND `pet_id` IS NULL;

UPDATE `item_effects` SET `spell_id` = `value_min`, `value_min` = 0, `value_max` = 0
WHERE `kind` IN (10, 12, 13) AND `spell_id` IS NULL;

UPDATE `item_effects` SET `color_id` = `value_min`, `value_min` = 0, `value_max` = 0
WHERE `kind` = 11 AND `color_id` IS NULL;

UPDATE `item_effects` SET `gameobject_id` = `value_min`, `lifetime_seconds` = `value_max`, `value_min` = 0, `value_max` = 0
WHERE `kind` = 14 AND `gameobject_id` IS NULL;
