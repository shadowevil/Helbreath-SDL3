-- release: 0.4.0-alpha
-- content sha256: fab572e64935d4dc1ad784f634dea01dcf93c9385f2197e034c998e1a3f85e19
-- content sha256 (name form): 85ea5b038732edcfa8a7299dad04b44b7398211b4ec0c8ecde42e1fb7eae655c
-- HB-0562: the private-message command, in the shape of 0091. Whisper is a chat channel: '/to <player>' enters it with
-- that player as the target and takes no text; the next lines typed go to them, and '/to' again retargets. A social
-- command (category 4) open to every player (role level 0).
--   6 'to': a player (5 player_name), required.
-- Id 6 follows 5 (removeitem); the server's chat_command_id enum holds it. Re-running converges: every row upserts.

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(6, 'to', 0, 'chatcmd.to.desc', 4)
AS new ON DUPLICATE KEY UPDATE `invoker` = new.`invoker`, `role_level` = new.`role_level`, `description_key` = new.`description_key`, `category` = new.`category`;

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `role_level`, `name_key`, `description_key`) VALUES
	(6, 0, 5, 0, 0, 'chatcmd.to.param.player', 'chatcmd.to.param.player.desc')
AS new ON DUPLICATE KEY UPDATE `value_kind` = new.`value_kind`, `is_optional` = new.`is_optional`, `role_level` = new.`role_level`, `name_key` = new.`name_key`, `description_key` = new.`description_key`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.to.desc', 'enUS', 'Whisper to a player: the lines you type next go to them.'),
	('chatcmd.to.param.player', 'enUS', 'player'),
	('chatcmd.to.param.player.desc', 'enUS', 'Who to whisper to.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
