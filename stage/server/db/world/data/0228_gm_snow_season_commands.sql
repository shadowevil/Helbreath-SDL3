-- release: 0.4.5-alpha
-- content sha256: f17fa3c347ab550bce2c4e6b0fa8ab5b332ef2f071cb7add6f78b06f5b999865
-- HB-0905: the GM /snow and /season commands.
--   /snow [depth] [--clear] sets the snow depth on the GM's map (0 bare .. 1 deepest), --clear sets it to 0, and bare it
--   names the depth. /season [--date YYYY-MM-DD] [--off] previews the season on another date for this server run,
--   --off returns to the real date, and bare it names the season in force.
--   Both are server code; this file seeds their rows, their 4 parameters and their text.
-- Ids stated explicitly and measured free on 2026-12-08: chat commands 25 and 26 (0227 ended at 24).
-- Insert order: localization, chat commands, their parameters.

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.snow.desc', 'enUS', 'Set the snow depth on your map (0 to 1), clear it with --clear, or name it when left bare.'),
	('chatcmd.snow.param.depth', 'enUS', 'depth'),
	('chatcmd.snow.param.depth.desc', 'enUS', 'A depth from 0 (bare) to 1 (the deepest); leave it out to see the depth.'),
	('chatcmd.snow.param.clear', 'enUS', '--clear'),
	('chatcmd.snow.param.clear.desc', 'enUS', '--clear sets the depth to 0; it cannot be combined with a depth.'),
	('chatcmd.snow.ok', 'enUS', '{0}: snow depth set to {1}.'),
	('chatcmd.snow.status', 'enUS', '{0}: snow depth {1}.'),
	('chatcmd.snow.fail.value', 'enUS', '{0} is not a depth from 0 to 1.'),
	('chatcmd.snow.fail.both', 'enUS', 'Give a depth or --clear, not both.'),
	('chatcmd.snow.fail.map', 'enUS', '{0} holds no snow.'),
	('chatcmd.season.desc', 'enUS', 'Preview the season on another date for this server run with --date, return to the real date with --off, or name the season in force.'),
	('chatcmd.season.param.date', 'enUS', '--date'),
	('chatcmd.season.param.date.desc', 'enUS', 'The date to run the season on, as YYYY-MM-DD.'),
	('chatcmd.season.param.off', 'enUS', '--off'),
	('chatcmd.season.param.off.desc', 'enUS', '--off returns to the real date; it cannot be combined with --date.'),
	('chatcmd.season.status.forced.snow', 'enUS', 'The season runs on {0} for this server run: precipitation falls as snow, up to {1}, settling to {2}.'),
	('chatcmd.season.status.forced.rain', 'enUS', 'The season runs on {0} for this server run: precipitation falls as rain.'),
	('chatcmd.season.status.real.snow', 'enUS', 'The season runs on the real date, {0}: precipitation falls as snow, up to {1}, settling to {2}.'),
	('chatcmd.season.status.real.rain', 'enUS', 'The season runs on the real date, {0}: precipitation falls as rain.'),
	('chatcmd.season.fail.date', 'enUS', '{0} is not a date (YYYY-MM-DD).'),
	('chatcmd.season.fail.both', 'enUS', 'Give --date or --off, not both.');

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(25, 'snow', 50, 'chatcmd.snow.desc', 1),
	(26, 'season', 50, 'chatcmd.season.desc', 1);

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `is_value_optional`, `is_flag_only`, `role_level`, `name_key`, `description_key`) VALUES
	(25, 0, 3, 1, 0, 0, 50, 'chatcmd.snow.param.depth', 'chatcmd.snow.param.depth.desc'),
	(25, 1, 9, 1, 0, 0, 50, 'chatcmd.snow.param.clear', 'chatcmd.snow.param.clear.desc'),
	(26, 0, 3, 1, 0, 1, 50, 'chatcmd.season.param.date', 'chatcmd.season.param.date.desc'),
	(26, 1, 9, 1, 0, 0, 50, 'chatcmd.season.param.off', 'chatcmd.season.param.off.desc');
