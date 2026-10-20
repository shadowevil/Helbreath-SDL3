-- release: 0.4.0-alpha
-- content sha256: 1239f50f82e61f500335cef1c8b9431d86a8e1fab1eb5e9c1700729f27421898
-- content sha256 (name form): 270ce2ac1f42336b20449876d7b703f95ca71717ce5d9a2844e4fce90475e1a7
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0634: '/r' and '/reply' whisper back to the last player who whispered you, in the shape of 0097 ('/to'). Both
-- are social commands (category 4) open to every player (role level 0), and both take the same one parameter:
--   0 message: the rest of the line (4 text_rest), required.
-- Two invokers are two rows because chat_commands.invoker is unique; the server maps ids 7 and 8 to the one reply
-- handler. Ids 7 and 8 follow 6 (to); the server's chat_command_id enum holds them. Re-running converges: every row
-- upserts.

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(7, 'r', 0, 'chatcmd.reply.desc', 4),
	(8, 'reply', 0, 'chatcmd.reply.desc', 4)
AS new ON DUPLICATE KEY UPDATE `invoker` = new.`invoker`, `role_level` = new.`role_level`, `description_key` = new.`description_key`, `category` = new.`category`;

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `role_level`, `name_key`, `description_key`) VALUES
	(7, 0, 4, 0, 0, 'chatcmd.reply.param.message', 'chatcmd.reply.param.message.desc'),
	(8, 0, 4, 0, 0, 'chatcmd.reply.param.message', 'chatcmd.reply.param.message.desc')
AS new ON DUPLICATE KEY UPDATE `value_kind` = new.`value_kind`, `is_optional` = new.`is_optional`, `role_level` = new.`role_level`, `name_key` = new.`name_key`, `description_key` = new.`description_key`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.reply.desc', 'enUS', 'Whisper back to the last player who whispered you.'),
	('chatcmd.reply.param.message', 'enUS', 'message'),
	('chatcmd.reply.param.message.desc', 'enUS', 'What to say.'),
	('chatcmd.reply.ok', 'enUS', 'Replying to {0}.'),
	('chatcmd.reply.fail.none', 'enUS', 'No one has whispered you yet.'),
	('chatcmd.reply.fail.offline', 'enUS', '{0} is not online.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
