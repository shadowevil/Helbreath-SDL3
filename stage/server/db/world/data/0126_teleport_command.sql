-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it)
-- HB-0678 (user, 2026-10-19): the /teleport GM command. "/teleport on|off" turns middle-click teleport on or off for the
-- caller: with it on, a middle-click on a tile moves the GM there. Omitting the argument toggles.
--   1. The command (the server's chat_command_id 10, free after 9 'rocks'): an admin command (category 1) gated at role
--      level 50, in the shape of 0125 /rocks. No dev_only gate.
--   2. One optional boolean parameter (value_kind 9), in the shape of /gm in 0074.
--   3. The enUS localization rows: the description, the parameter name and description, and the two status lines the
--      server sends (chatcmd.teleport.on / chatcmd.teleport.off).
-- Re-running converges: the rows upsert by key.

-- 1. the /teleport command
INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(10, 'teleport', 50, 'chatcmd.teleport.desc', 1)
AS new ON DUPLICATE KEY UPDATE `invoker` = new.`invoker`, `role_level` = new.`role_level`, `description_key` = new.`description_key`, `category` = new.`category`;

-- 2. its parameter
INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `role_level`, `name_key`, `description_key`) VALUES
	(10, 0, 9, 1, 50, 'chatcmd.teleport.param.state', 'chatcmd.teleport.param.state.desc')
AS new ON DUPLICATE KEY UPDATE `value_kind` = new.`value_kind`, `is_optional` = new.`is_optional`, `role_level` = new.`role_level`, `name_key` = new.`name_key`, `description_key` = new.`description_key`;

-- 3. localization
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.teleport.desc', 'enUS', 'Middle-click a tile to teleport there.'),
	('chatcmd.teleport.param.state', 'enUS', 'on|off'),
	('chatcmd.teleport.param.state.desc', 'enUS', 'Turn middle-click teleport on or off; leave empty to toggle.'),
	('chatcmd.teleport.on', 'enUS', 'Teleport on: middle-click a tile to move there.'),
	('chatcmd.teleport.off', 'enUS', 'Teleport off.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
