-- release: 0.4.5-alpha
-- HB-0753 / HB-0755: the Tile Editor's second batch of teleport fixes - gshop_2, wrhus_2 and elvine (the elvwrhus door) pads
--   moved onto the door tiles the user authored in game. Per source tile the final state is the added destination, else the row is deleted.
-- Keyed by source map + tile (the table has no unique key on it): deletes first, then UPDATE where a row stays but its
-- destination differs, then INSERT ... WHERE NOT EXISTS for new pads. Re-running converges.

-- 1. pads removed
DELETE FROM `map_teleports` WHERE `source_map_id` = 54 AND `source_x` = 50 AND `source_y` = 36;
DELETE FROM `map_teleports` WHERE `source_map_id` = 54 AND `source_x` = 49 AND `source_y` = 36;
DELETE FROM `map_teleports` WHERE `source_map_id` = 76 AND `source_x` = 54 AND `source_y` = 33;
DELETE FROM `map_teleports` WHERE `source_map_id` = 76 AND `source_x` = 53 AND `source_y` = 34;
DELETE FROM `map_teleports` WHERE `source_map_id` = 76 AND `source_x` = 54 AND `source_y` = 34;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 89 AND `source_y` = 176;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 88 AND `source_y` = 175;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 87 AND `source_y` = 174;

-- 2. pads whose destination changes in place
UPDATE `map_teleports` SET `dest_map_id` = 35, `dest_x` = 203, `dest_y` = 130 WHERE `source_map_id` = 76 AND `source_x` = 54 AND `source_y` = 35 AND (`dest_map_id` <> 35 OR `dest_x` <> 203 OR `dest_y` <> 130);
UPDATE `map_teleports` SET `dest_map_id` = 35, `dest_x` = 203, `dest_y` = 130 WHERE `source_map_id` = 76 AND `source_x` = 53 AND `source_y` = 35 AND (`dest_map_id` <> 35 OR `dest_x` <> 203 OR `dest_y` <> 130);
UPDATE `map_teleports` SET `dest_map_id` = 39, `dest_x` = 56, `dest_y` = 36 WHERE `source_map_id` = 35 AND `source_x` = 89 AND `source_y` = 175 AND (`dest_map_id` <> 39 OR `dest_x` <> 56 OR `dest_y` <> 36);
UPDATE `map_teleports` SET `dest_map_id` = 39, `dest_x` = 56, `dest_y` = 36 WHERE `source_map_id` = 35 AND `source_x` = 88 AND `source_y` = 174 AND (`dest_map_id` <> 39 OR `dest_x` <> 56 OR `dest_y` <> 36);
UPDATE `map_teleports` SET `dest_map_id` = 39, `dest_x` = 56, `dest_y` = 36 WHERE `source_map_id` = 35 AND `source_x` = 94 AND `source_y` = 176 AND (`dest_map_id` <> 39 OR `dest_x` <> 56 OR `dest_y` <> 36);
UPDATE `map_teleports` SET `dest_map_id` = 39, `dest_x` = 56, `dest_y` = 36 WHERE `source_map_id` = 35 AND `source_x` = 90 AND `source_y` = 175 AND (`dest_map_id` <> 39 OR `dest_x` <> 56 OR `dest_y` <> 36);

-- 3. pads added
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 76, 54, 35, 35, 203, 130 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 76 AND `source_x` = 54 AND `source_y` = 35);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 76, 53, 35, 35, 203, 130 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 76 AND `source_x` = 53 AND `source_y` = 35);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 89, 175, 39, 56, 36 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 89 AND `source_y` = 175);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 88, 174, 39, 56, 36 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 88 AND `source_y` = 174);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 94, 176, 39, 56, 36 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 94 AND `source_y` = 176);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 90, 175, 39, 56, 36 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 90 AND `source_y` = 175);
