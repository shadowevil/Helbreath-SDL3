-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it)
-- HB-0676 (user, 2026-10-19): the dungeon rock spawner replaces the hand-placed test spawn area. The columns
-- maps.rock_density / maps.rock_tier and the tables rock_tier_weights / rock_tier_gameobjects are the schema pass's;
-- this file is their data.
--   1. Per-map settings. Standard density 50 (the cap is density/100 * 1/20 of the walkable pool); middled1n and
--      middled1x, the two halves of the underground dungeon, get half (25). Tiers: aresdend1, elvined1 T1;
--      middled1n, dglv2 T2; middled1x, dglv3, toh1 T3; toh2 T4; dglv4, toh3 T5. Every other map keeps density 0.
--   2. rock_tier_weights: the cumulative roll, per-mille; a map of tier N rolls tiers 1..N and each row set sums to 1000.
--   3. rock_tier_gameobjects: the rock types of each tier, equal weight (T1 1037; T2 1039-1044; T3 1045-1050;
--      T4 1051-1056; T5 1036).
--   4. Test spawn area 1 on map `default` (143,30 10x12, five rocks) is DELETED with its members: it was a stand-in for
--      this spawner, nothing references it (gameobject_spawn_area_members cascades), and the rocks it kept alive are
--      now drawn by the tier tables. Deleted rather than deactivated so no dead area lingers in the content.
--   5. The /rocks GM command (the server's chat_command_id 9, free after 8 'reply'), in the shape of 0085 /spawn: an admin
--      command (category 1) gated at role level 50, one optional map_ref parameter (value_kind 8); it writes a map's rocks,
--      cap and clusters to the server log. chatcmd.rocks.ok takes {0} the map, chatcmd.rocks.fail.none {0} the map.
-- Re-running converges: the settings are UPDATEs by name, the rows upsert by key, the delete is by key.

-- 1. map settings
UPDATE `maps` SET `rock_density` = 50, `rock_tier` = 1 WHERE `internal_name` IN ('aresdend1', 'elvined1');
UPDATE `maps` SET `rock_density` = 25, `rock_tier` = 2 WHERE `internal_name` = 'middled1n';
UPDATE `maps` SET `rock_density` = 50, `rock_tier` = 2 WHERE `internal_name` = 'dglv2';
UPDATE `maps` SET `rock_density` = 25, `rock_tier` = 3 WHERE `internal_name` = 'middled1x';
UPDATE `maps` SET `rock_density` = 50, `rock_tier` = 3 WHERE `internal_name` IN ('dglv3', 'toh1');
UPDATE `maps` SET `rock_density` = 50, `rock_tier` = 4 WHERE `internal_name` = 'toh2';
UPDATE `maps` SET `rock_density` = 50, `rock_tier` = 5 WHERE `internal_name` IN ('dglv4', 'toh3');

-- 2. the cumulative tier roll
INSERT INTO `rock_tier_weights` (`map_tier`, `rock_tier`, `weight_permille`) VALUES
	(1, 1, 1000),
	(2, 1, 600), (2, 2, 400),
	(3, 1, 400), (3, 2, 350), (3, 3, 250),
	(4, 1, 300), (4, 2, 300), (4, 3, 250), (4, 4, 150),
	(5, 1, 250), (5, 2, 250), (5, 3, 250), (5, 4, 150), (5, 5, 100)
AS new ON DUPLICATE KEY UPDATE `weight_permille` = new.`weight_permille`;

-- 3. the rock types of each tier
INSERT INTO `rock_tier_gameobjects` (`rock_tier`, `gameobject_id`, `weight`) VALUES
	(1, 1037, 1),
	(2, 1039, 1), (2, 1040, 1), (2, 1041, 1), (2, 1042, 1), (2, 1043, 1), (2, 1044, 1),
	(3, 1045, 1), (3, 1046, 1), (3, 1047, 1), (3, 1048, 1), (3, 1049, 1), (3, 1050, 1),
	(4, 1051, 1), (4, 1052, 1), (4, 1053, 1), (4, 1054, 1), (4, 1055, 1), (4, 1056, 1),
	(5, 1036, 1)
AS new ON DUPLICATE KEY UPDATE `weight` = new.`weight`;

-- 4. retire the test spawn area
DELETE FROM `gameobject_spawn_area_members` WHERE `area_id` = 1;
DELETE FROM `gameobject_spawn_areas` WHERE `id` = 1 AND `map_id` = 1;

-- 5. the /rocks command
INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(9, 'rocks', 50, 'chatcmd.rocks.desc', 1)
AS new ON DUPLICATE KEY UPDATE `invoker` = new.`invoker`, `role_level` = new.`role_level`, `description_key` = new.`description_key`, `category` = new.`category`;

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `role_level`, `name_key`, `description_key`) VALUES
	(9, 0, 8, 1, 50, 'chatcmd.rocks.param.map', 'chatcmd.rocks.param.map.desc')
AS new ON DUPLICATE KEY UPDATE `value_kind` = new.`value_kind`, `is_optional` = new.`is_optional`, `role_level` = new.`role_level`, `name_key` = new.`name_key`, `description_key` = new.`description_key`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.rocks.desc', 'enUS', 'List a map''s rocks, cap and clusters in the server log.'),
	('chatcmd.rocks.param.map', 'enUS', 'map'),
	('chatcmd.rocks.param.map.desc', 'enUS', 'The map to report; your own map when left out.'),
	('chatcmd.rocks.ok', 'enUS', 'Rock report for {0} written to the server log.'),
	('chatcmd.rocks.fail.none', 'enUS', '{0} has no rock spawner.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
