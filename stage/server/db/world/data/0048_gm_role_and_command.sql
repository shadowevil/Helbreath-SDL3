-- release: 0.2.0-alpha
-- content sha256: e11be6e698b0b21cd8a97d4b8229fc555ab529cdfab9671dced739e2dbcecf5c
-- content sha256 (name form): 2f9020b2507ce0e442119b3474fb7c37de007c47630a1b53a83fff3046002f3f
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0479: the /gm command. Role level 50 is the Game Master, between a player (0) and an admin (100). Command id 1 is
-- 'gm' (the server's chat_command_id::gm), gated at level 50, with one optional text_word parameter ("on" or "off";
-- left out it toggles). The name_key and description_key values are localization keys; the two chatcmd.gm.ok.* keys are the
-- success replies the server names in the result's first argument. Granting the role stays a hand edit of
-- hb_player.character_roles.
INSERT INTO `roles` (`id`, `role_level`, `name_key`) VALUES
	(3, 50, 'role.gm')
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `role_level` = new.`role_level`, `name_key` = new.`name_key`;

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`) VALUES
	(1, 'gm', 50, 'chatcmd.gm.desc')
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `invoker` = new.`invoker`, `role_level` = new.`role_level`, `description_key` = new.`description_key`;

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `role_level`, `name_key`, `description_key`) VALUES
	(1, 0, 3, 1, 50, 'chatcmd.gm.param.state', 'chatcmd.gm.param.state.desc')
AS new ON DUPLICATE KEY UPDATE `command_id` = new.`command_id`, `position` = new.`position`, `value_kind` = new.`value_kind`, `is_optional` = new.`is_optional`, `role_level` = new.`role_level`, `name_key` = new.`name_key`, `description_key` = new.`description_key`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('role.gm', 'enUS', 'Game Master'),
	('chatcmd.gm.desc', 'enUS', 'Turn GM mode on or off.'),
	('chatcmd.gm.param.state', 'enUS', 'on|off'),
	('chatcmd.gm.param.state.desc', 'enUS', 'Leave it out to toggle.'),
	('chatcmd.gm.ok.on', 'enUS', 'GM mode on.'),
	('chatcmd.gm.ok.off', 'enUS', 'GM mode off.')
AS new ON DUPLICATE KEY UPDATE `key` = new.`key`, `locale` = new.`locale`, `text` = new.`text`;
