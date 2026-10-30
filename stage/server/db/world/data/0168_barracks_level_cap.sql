-- release: 0.4.5-alpha
-- HB-0781: the barracks level cap. The model gains maps.max_level (0 = no cap, N = the highest level allowed in); the
--   eight barracks rooms (Aresden and Elvine, level 1 and 2, rooms 1 and 2) are capped at 29.
-- Each UPDATE is keyed by id and guarded on internal_name. Re-running converges (fixed value).

UPDATE `maps` SET `max_level` = 29 WHERE `id` = 4 AND `internal_name` = 'abarrackslv1rm1';
UPDATE `maps` SET `max_level` = 29 WHERE `id` = 5 AND `internal_name` = 'abarrackslv1rm2';
UPDATE `maps` SET `max_level` = 29 WHERE `id` = 6 AND `internal_name` = 'abarrackslv2rm1';
UPDATE `maps` SET `max_level` = 29 WHERE `id` = 7 AND `internal_name` = 'abarrackslv2rm2';
UPDATE `maps` SET `max_level` = 29 WHERE `id` = 30 AND `internal_name` = 'ebarrackslv1rm1';
UPDATE `maps` SET `max_level` = 29 WHERE `id` = 31 AND `internal_name` = 'ebarrackslv1rm2';
UPDATE `maps` SET `max_level` = 29 WHERE `id` = 32 AND `internal_name` = 'ebarrackslv2rm1';
UPDATE `maps` SET `max_level` = 29 WHERE `id` = 33 AND `internal_name` = 'ebarrackslv2rm2';
