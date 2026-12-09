-- release: 0.4.5-alpha
-- content sha256: d63a6300dd5dfc09c4923f8adb020c9d08cf56edaf6b76a32e2a051e2245c317
-- HB-0905: the GM /weather command. /weather [level] [--clear] sets the weather level on the GM's map (0 dry .. 1 the
--   heaviest storm), --clear sets it dry, and bare it names the level.
--   The command is server code; this file seeds its row, its 2 parameters and its text.
-- Id stated explicitly and measured free on 2026-12-08: chat command 27 (0228 ended at 26).
-- Insert order: localization, chat commands, their parameters.

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.weather.desc', 'enUS', 'Set the weather level on your map (0 dry to 1 the heaviest storm), clear it with --clear, or name it when left bare.'),
	('chatcmd.weather.param.level', 'enUS', 'level'),
	('chatcmd.weather.param.level.desc', 'enUS', 'A level from 0 (dry) to 1 (the heaviest storm); leave it out to see the level.'),
	('chatcmd.weather.param.clear', 'enUS', '--clear'),
	('chatcmd.weather.param.clear.desc', 'enUS', '--clear sets the weather dry; it cannot be combined with a level.'),
	('chatcmd.weather.ok', 'enUS', '{0}: weather level set to {1}.'),
	('chatcmd.weather.status', 'enUS', '{0}: weather level {1}.'),
	('chatcmd.weather.fail.value', 'enUS', '{0} is not a level from 0 to 1.'),
	('chatcmd.weather.fail.both', 'enUS', 'Give a level or --clear, not both.'),
	('chatcmd.weather.fail.map', 'enUS', '{0} holds no weather.');

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(27, 'weather', 50, 'chatcmd.weather.desc', 1);

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `is_value_optional`, `is_flag_only`, `role_level`, `name_key`, `description_key`) VALUES
	(27, 0, 3, 1, 0, 0, 50, 'chatcmd.weather.param.level', 'chatcmd.weather.param.level.desc'),
	(27, 1, 9, 1, 0, 0, 50, 'chatcmd.weather.param.clear', 'chatcmd.weather.param.clear.desc');
