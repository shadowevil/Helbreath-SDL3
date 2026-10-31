-- release: 0.4.5-alpha
-- HB-0799d (user, 2026-10-30): the sixteen Silent Gods statues placed on travelerzone (Crossroads) are removed from the world;
--   the user re-places them with the dev placement dialog. Only the gameobject_spawns rows of gameobjects 1063-1078 on that map
--   are deleted. The catalog rows (gameobjects 1063-1078) and their gameobject_footprints (the plus shape) stay, because
--   re-placing needs them. Re-running finds no rows and deletes nothing.

DELETE `s` FROM `gameobject_spawns` AS `s`
	JOIN `maps` AS `m` ON `m`.`internal_name` = 'travelerzone' AND `s`.`map_id` = `m`.`id`
WHERE `s`.`gameobject_id` BETWEEN 1063 AND 1078;
