-- release: 0.4.5-alpha
-- content sha256: 08febe3a9b4e43dcfe64e4e7185cac9e9a264d5235ad3532a18166f489a81e8b
-- HB-0718: the GM /goto command. /goto <map> [x y] [player] moves a character to a map: to the tile (x, y) when both
--   are given and stand-able, else to the map's start point or the nearest free tile. --player names someone else.
--   The map is a map_ref (internal name or id); x and y are optional and come as a pair.
--   The command is server code (cmd_goto); this file seeds its row, its 4 parameters and its text.
-- Id stated explicitly and measured free on 2026-11-09: chat command 24 (0226 ended at 23).
-- Insert order: localization, chat commands, their parameters.

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.goto.desc', 'enUS', 'Move a character to a map, to a tile when x and y are given and stand-able, else to the map''s start point or the nearest free tile. --player names someone else.'),
	('chatcmd.goto.param.map', 'enUS', 'map'),
	('chatcmd.goto.param.map.desc', 'enUS', 'The map, by internal name or id.'),
	('chatcmd.goto.param.x', 'enUS', 'x'),
	('chatcmd.goto.param.x.desc', 'enUS', 'The tile column; give it with y, or leave both out.'),
	('chatcmd.goto.param.y', 'enUS', 'y'),
	('chatcmd.goto.param.y.desc', 'enUS', 'The tile row; give it with x, or leave both out.'),
	('chatcmd.goto.param.player', 'enUS', 'player'),
	('chatcmd.goto.param.player.desc', 'enUS', 'The player to move; leave it out for yourself.'),
	('chatcmd.goto.ok', 'enUS', '{0}: moved to {1} at {2}, {3}.'),
	('chatcmd.goto.fallback', 'enUS', '{0}: moved to {1} at {2}, {3} (the tile asked was not free to stand on).'),
	('chatcmd.goto.fail.map', 'enUS', 'No map named {0}.'),
	('chatcmd.goto.fail.tile', 'enUS', 'Give both x and y, or neither.'),
	('chatcmd.goto.fail.player', 'enUS', '{0} is not in the world.'),
	('chatcmd.goto.fail.warp', 'enUS', '{0} could not be placed on {1}.');

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(24, 'goto', 50, 'chatcmd.goto.desc', 1);

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `is_value_optional`, `is_flag_only`, `role_level`, `name_key`, `description_key`) VALUES
	(24, 0, 8, 0, 0, 0, 50, 'chatcmd.goto.param.map', 'chatcmd.goto.param.map.desc'),
	(24, 1, 2, 1, 0, 0, 50, 'chatcmd.goto.param.x', 'chatcmd.goto.param.x.desc'),
	(24, 2, 2, 1, 0, 0, 50, 'chatcmd.goto.param.y', 'chatcmd.goto.param.y.desc'),
	(24, 3, 5, 1, 0, 0, 50, 'chatcmd.goto.param.player', 'chatcmd.goto.param.player.desc');
