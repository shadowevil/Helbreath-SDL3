-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it)
-- HB-0724: the /god GM command. "/god on|off" turns god mode on or off for the caller: no damage of any kind, and no
-- creature attacks the caller. Omitting the argument toggles.
--   1. The command (the server's chat_command_id 11, free after 10 'teleport'): an admin command (category 1) gated at
--      role level 50, in the shape of 0126 /teleport. No dev_only gate.
--   2. One optional boolean parameter (value_kind 9), in the shape of /teleport in 0126.
--   3. The enUS localization rows: the description, the parameter name and description, and the two status lines the
--      server sends (chatcmd.god.on / chatcmd.god.off).
-- Re-running converges: the rows upsert by key.

-- 1. the /god command
INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(11, 'god', 50, 'chatcmd.god.desc', 1)
AS new ON DUPLICATE KEY UPDATE `invoker` = new.`invoker`, `role_level` = new.`role_level`, `description_key` = new.`description_key`, `category` = new.`category`;

-- 2. its parameter
INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `role_level`, `name_key`, `description_key`) VALUES
	(11, 0, 9, 1, 50, 'chatcmd.god.param.state', 'chatcmd.god.param.state.desc')
AS new ON DUPLICATE KEY UPDATE `value_kind` = new.`value_kind`, `is_optional` = new.`is_optional`, `role_level` = new.`role_level`, `name_key` = new.`name_key`, `description_key` = new.`description_key`;

-- 3. localization
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.god.desc', 'enUS', 'Turn god mode on or off: no damage of any kind, and no creature attacks you.'),
	('chatcmd.god.param.state', 'enUS', 'state'),
	('chatcmd.god.param.state.desc', 'enUS', 'on or off; leave it out to toggle.'),
	('chatcmd.god.on', 'enUS', 'God mode on.'),
	('chatcmd.god.off', 'enUS', 'God mode off.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
