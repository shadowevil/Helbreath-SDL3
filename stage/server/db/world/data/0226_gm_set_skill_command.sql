-- release: 0.4.5-alpha
-- content sha256: 1759d659045a48234273ed0fe8f18b548f5b10ad0b0a29b5ffaa2a6078084a82
-- HB-0903: the GM /setskill command. /setskill <profession> <level> [player] sets a profession skill level on a
--   character, learning the profession first when it is missing (no trainer, no cost). The level is held to the
--   profession range; --player names someone else.
--   The profession is a text word, matched server-side by id or internal name (no profession value kind exists).
--   The command is server code (cmd_set_skill); this file seeds its row, its 3 parameters and its text.
-- Id stated explicitly and measured free on 2026-11-09: chat command 23 (0217 ended at 22).
-- Insert order: localization, chat commands, their parameters.

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.set_skill.desc', 'enUS', 'Set a profession skill level on a character, learning the profession first when it is missing (no trainer, no cost). The level is held to the profession range. --player names someone else.'),
	('chatcmd.set_skill.param.profession', 'enUS', 'profession'),
	('chatcmd.set_skill.param.profession.desc', 'enUS', 'The profession, by internal name or id (for example mining, alchemy).'),
	('chatcmd.set_skill.param.level', 'enUS', 'level'),
	('chatcmd.set_skill.param.level.desc', 'enUS', 'The skill level to set; held to the profession range (1 to its maximum).'),
	('chatcmd.set_skill.param.player', 'enUS', 'player'),
	('chatcmd.set_skill.param.player.desc', 'enUS', 'The player to change; leave it out for yourself.'),
	('chatcmd.set_skill.ok', 'enUS', '{0}: {1} is now skill {2}.'),
	('chatcmd.set_skill.learned', 'enUS', '{0}: learned {1} and set it to skill {2}.'),
	('chatcmd.set_skill.capped', 'enUS', '{0}: {1} is held to skill {2} (asked {3}).'),
	('chatcmd.set_skill.learned_capped', 'enUS', '{0}: learned {1}, held to skill {2} (asked {3}).'),
	('chatcmd.set_skill.fail.profession', 'enUS', 'No profession named {0}.'),
	('chatcmd.set_skill.fail.player', 'enUS', '{0} is not in the world.');

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(23, 'setskill', 50, 'chatcmd.set_skill.desc', 1);

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `is_value_optional`, `is_flag_only`, `role_level`, `name_key`, `description_key`) VALUES
	(23, 0, 3, 0, 0, 0, 50, 'chatcmd.set_skill.param.profession', 'chatcmd.set_skill.param.profession.desc'),
	(23, 1, 2, 0, 0, 0, 50, 'chatcmd.set_skill.param.level', 'chatcmd.set_skill.param.level.desc'),
	(23, 2, 5, 1, 0, 0, 50, 'chatcmd.set_skill.param.player', 'chatcmd.set_skill.param.player.desc');
