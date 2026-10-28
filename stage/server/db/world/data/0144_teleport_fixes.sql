-- release: 0.4.5-alpha
-- HB-0753 / HB-0755: the Tile Editor's teleport fixes for elvine, cityhall_2 and wzdtwr_2 - pads moved onto the door tiles
--   the user authored in game. Per source tile the final state is the added destination, else the row is deleted.
-- Keyed by source map + tile (the table has no unique key on it): deletes first, then UPDATE where a row stays,
-- then INSERT ... WHERE NOT EXISTS for new pads. Re-running converges.

-- 1. pads removed
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 230 AND `source_y` = 151;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 225 AND `source_y` = 152;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 225 AND `source_y` = 151;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 199 AND `source_y` = 129;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 198 AND `source_y` = 128;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 197 AND `source_y` = 127;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 137 AND `source_y` = 133;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 136 AND `source_y` = 133;
DELETE FROM `map_teleports` WHERE `source_map_id` = 23 AND `source_x` = 59 AND `source_y` = 42;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 78 AND `source_y` = 141;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 181 AND `source_y` = 77;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 180 AND `source_y` = 77;
DELETE FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 181 AND `source_y` = 76;
DELETE FROM `map_teleports` WHERE `source_map_id` = 79 AND `source_x` = 41 AND `source_y` = 32;
DELETE FROM `map_teleports` WHERE `source_map_id` = 79 AND `source_x` = 40 AND `source_y` = 32;
DELETE FROM `map_teleports` WHERE `source_map_id` = 79 AND `source_x` = 40 AND `source_y` = 33;

-- 2. pads whose destination changes in place

-- 3. pads added
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 228, 152, 54, 50, 39 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 228 AND `source_y` = 152);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 229, 151, 54, 50, 39 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 229 AND `source_y` = 151);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 227, 152, 54, 50, 39 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 227 AND `source_y` = 152);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 226, 151, 54, 50, 39 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 226 AND `source_y` = 151);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 200, 128, 76, 56, 36 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 200 AND `source_y` = 128);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 199, 128, 76, 56, 36 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 199 AND `source_y` = 128);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 198, 127, 76, 56, 36 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 198 AND `source_y` = 127);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 204, 129, 76, 56, 36 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 204 AND `source_y` = 129);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 136, 132, 23, 57, 43 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 136 AND `source_y` = 132);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 23, 59, 43, 35, 149, 131 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 23 AND `source_x` = 59 AND `source_y` = 43);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 23, 57, 41, 35, 149, 131 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 23 AND `source_x` = 57 AND `source_y` = 41);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 78, 140, 50, 54, 41 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 78 AND `source_y` = 140);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 180, 76, 79, 43, 34 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 180 AND `source_y` = 76);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 179, 77, 79, 43, 34 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 179 AND `source_y` = 77);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 35, 181, 75, 79, 43, 34 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 35 AND `source_x` = 181 AND `source_y` = 75);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 79, 42, 32, 35, 181, 78 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 79 AND `source_x` = 42 AND `source_y` = 32);
INSERT INTO `map_teleports` (`source_map_id`, `source_x`, `source_y`, `dest_map_id`, `dest_x`, `dest_y`) SELECT 79, 41, 33, 35, 181, 78 FROM DUAL WHERE NOT EXISTS (SELECT 1 FROM `map_teleports` WHERE `source_map_id` = 79 AND `source_x` = 41 AND `source_y` = 33);
