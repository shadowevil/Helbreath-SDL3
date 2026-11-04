-- release: 0.4.5-alpha
-- HB-0866: the GM chat command /reset <stat|mastery|profession|level> [--player Name]. It undoes one kind of character
--   progress at once: stat (every stat to 10, all points returned), mastery (every mastery to 0), profession (every
--   profession unlearned) or level (level 1, stats reset). Without --player it acts on the caller.
-- Ids stated explicitly and measured free on 2026-11-04: chat command 18 (0201 ends at 16, 0203 added 17).
-- Insert order: localization, chat command, its parameters.

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.reset.desc', 'enUS', 'Reset a character: stat (every stat to 10, all points returned), mastery (every mastery to 0), profession (every profession unlearned) or level (level 1, stats reset). --player names someone else.'),
	('chatcmd.reset.param.what', 'enUS', 'what'),
	('chatcmd.reset.param.what.desc', 'enUS', 'stat, mastery, profession or level.'),
	('chatcmd.reset.param.player', 'enUS', 'player'),
	('chatcmd.reset.param.player.desc', 'enUS', 'The player to reset; leave it out for yourself.'),
	('chatcmd.reset.done.stat', 'enUS', '{0}: every stat is 10 again, {1} points to spend.'),
	('chatcmd.reset.done.mastery', 'enUS', '{0}: every mastery is back to 0.'),
	('chatcmd.reset.done.profession', 'enUS', '{0}: every profession is unlearned.'),
	('chatcmd.reset.done.level', 'enUS', '{0}: back to level 1, every stat is 10 again, {1} points to spend.'),
	('chatcmd.reset.fail.what', 'enUS', 'Reset what? Use stat, mastery, profession or level.'),
	('chatcmd.reset.fail.player', 'enUS', '{0} is not in the world.');

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(18, 'reset', 50, 'chatcmd.reset.desc', 1);

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `is_value_optional`, `is_flag_only`, `role_level`, `name_key`, `description_key`) VALUES
	(18, 0, 3, 0, 0, 0, 50, 'chatcmd.reset.param.what', 'chatcmd.reset.param.what.desc'),
	(18, 1, 5, 1, 0, 0, 50, 'chatcmd.reset.param.player', 'chatcmd.reset.param.player.desc');
