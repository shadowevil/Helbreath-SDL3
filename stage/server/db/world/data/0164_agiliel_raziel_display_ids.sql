-- release: 0.4.5-alpha
-- HB-0775: the user re-pointed the art of two amulets and the game had not caught up: phylactery_of_agiliel (63) shows display 343
--   and kamea_of_raziel (64) shows display 342 (they were swapped). Each is set explicitly by id, guarded on item_name, so a re-run
--   converges.

UPDATE `items` SET `display_id` = 343 WHERE `id` = 63 AND `item_name` = 'phylactery_of_agiliel';
UPDATE `items` SET `display_id` = 342 WHERE `id` = 64 AND `item_name` = 'kamea_of_raziel';
