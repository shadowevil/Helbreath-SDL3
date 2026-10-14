-- release: 0.3.0-alpha
-- HB-0477: the /reload command. Command id 2 is 'reload' (the server's chat_command_id::reload), an admin command
-- (category 1) gated at role level 50, the Game Master, with no parameters. It applies the data migrations not yet
-- recorded and reloads the content they changed, without a restart. chatcmd.reload.ok / .ok_partial are its replies:
-- {0} the content groups reloaded, {1} the migrations applied, {2} what was refused.
INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(2, 'reload', 50, 'chatcmd.reload.desc', 1)
AS new ON DUPLICATE KEY UPDATE `invoker` = new.`invoker`, `role_level` = new.`role_level`, `description_key` = new.`description_key`,
`category` = new.`category`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.reload.desc', 'enUS', 'Apply new data migrations and reload changed content without a restart'),
	('chatcmd.reload.ok', 'enUS', 'Reloaded {0} group(s), applied {1} migration(s)'),
	('chatcmd.reload.ok_partial', 'enUS', 'Reloaded {0} group(s), applied {1} migration(s); refused: {2}')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
