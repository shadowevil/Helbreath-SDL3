-- release: 0.4.5-alpha
-- HB-0752: shared map layouts. maps.layout_map_id (the model's column) names the map whose .map file supplies this map's tiles;
--   NULL = the map's own file. The 16 instance maps below point at their reference layout (user ruling 2026-10-28: all warehouses
--   are one layout, and the Elvine buildings are applied everywhere). Everything else stays per map: id, teleports, spawns, objects.
-- A layout map keeps NULL (no chains). Joined by internal_name so no id is hard-coded. Re-running converges.

UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'bsmith_2' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('bsmith_1', 'bsmith_1f', 'bsmith_2f');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'gshop_2' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('gshop_1', 'gshop_1f', 'gshop_2f');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'wrhus_2' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('wrhus_1', 'wrhus_1f', 'wrhus_2f', 'elvwrhus', 'arewrhus');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'cath_2' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('cath_1');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'cityhall_2' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('cityhall_1');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'cmdhall_2' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('cmdhall_1');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'gldhall_2' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('gldhall_1');
UPDATE `maps` AS `m` JOIN `maps` AS `r` ON `r`.`internal_name` = 'wzdtwr_2' SET `m`.`layout_map_id` = `r`.`id` WHERE `m`.`internal_name` IN ('wzdtwr_1');
