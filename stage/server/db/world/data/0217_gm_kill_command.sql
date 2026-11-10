-- release: 0.4.5-alpha
-- content sha256: 70887978f295f1c6431148eeb54f18e7d55ffc33bd0ea19f6affed888f91b7b3
-- HB-0882: the GM /kill command. /kill --radius N (required) kills every creature within N tiles (1 to 40) of the GM.
--   The GM is credited as the killer, so drops and kill statistics apply; players are never touched.
--   The command is server code (cmd_kill); this file seeds its row, its one flag parameter and its text.
-- Id stated explicitly and measured free on 2026-11-08: chat command 22 (0214 ended at 21; DEV holds 1-21).
-- Insert order: localization, chat commands, their parameters.

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.kill.desc', 'enUS', 'Kill every creature within --radius tiles (1 to 40) of you. You are credited as the killer, so drops and kill statistics apply. Never players.'),
	('chatcmd.kill.param.radius', 'enUS', 'radius'),
	('chatcmd.kill.param.radius.desc', 'enUS', 'Kill every creature within this many tiles (1 to 40).'),
	('chatcmd.kill.ok', 'enUS', 'Killed {0} creature(s).'),
	('chatcmd.kill.fail.none', 'enUS', 'No creature within reach.');

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(22, 'kill', 50, 'chatcmd.kill.desc', 1);

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `is_value_optional`, `is_flag_only`, `role_level`, `name_key`, `description_key`) VALUES
	(22, 0, 2, 0, 0, 1, 50, 'chatcmd.kill.param.radius', 'chatcmd.kill.param.radius.desc');
