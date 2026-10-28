-- release: 0.4.5-alpha
-- HB-0752: more shared map layouts (see 0149). The Aresden barracks (four rooms: level 1 room 1/2, level 2 room 1/2) and the
--   Aresden jail are byte-identical to their Elvine twins; resurr2 to resurr1; fightzone2, 3 and 9 to fightzone1. Each points at
--   the reference map's file; teleports, spawns and objects stay per map. Joined by internal_name so no id is hard-coded.
-- A layout map keeps NULL (no chains). Re-running converges.

UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'elvbrk11' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('arebrk11');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'elvbrk12' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('arebrk12');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'elvbrk21' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('arebrk21');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'elvbrk22' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('arebrk22');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'elvjail' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('arejail');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'resurr1' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('resurr2');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'fightzone1' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('fightzone2', 'fightzone3', 'fightzone9');
