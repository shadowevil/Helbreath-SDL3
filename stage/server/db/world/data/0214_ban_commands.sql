-- release: 0.4.5-alpha
-- content sha256: 96797c614071385401fb887c2000a887dec9e3b6814e8e86b82de0a0ba825e19
-- content sha256 (name form): 25bec3231ca2a3750865e028aa33296ac3a95d5a20cc5536451b6d58cbe171e9
-- HB-0886: the GM ban commands. /ban <player> [--hours N | --days N] [--machine] [--account] <reason> bans an account:
--   permanent by default, temporary with a duration, and with --machine every machine its connection ledger names too
--   (always permanent). /unban <player> [--account] [note] lifts every active ban; /baninfo <player> [--account] shows
--   the active one. The ban rows live in hb_player (account_bans, banned_machine_parts); this file seeds the commands.
--   The reason and note are the rest of the line, after any flags (the parser reads flags before a trailing text_rest
--   when the command also has a boolean or flag-only parameter, HB-0886).
-- Ids stated explicitly and measured free on 2026-11-06: chat commands 19-21 (0201 ends at 16, 0203 added 17, 0204 18).
-- Insert order: localization, chat commands, their parameters.

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.ban.desc', 'enUS', 'Ban an account: permanent by default, temporary with --hours or --days, and with --machine every machine it used too (always permanent). --account reads the name as an account. The reason is the rest of the line.'),
	('chatcmd.ban.param.player', 'enUS', 'player'),
	('chatcmd.ban.param.player.desc', 'enUS', 'The character (or with --account, the account) to ban.'),
	('chatcmd.ban.param.hours', 'enUS', 'hours'),
	('chatcmd.ban.param.hours.desc', 'enUS', 'A temporary ban of this many hours.'),
	('chatcmd.ban.param.days', 'enUS', 'days'),
	('chatcmd.ban.param.days.desc', 'enUS', 'A temporary ban of this many days.'),
	('chatcmd.ban.param.machine', 'enUS', 'machine'),
	('chatcmd.ban.param.machine.desc', 'enUS', 'Also ban every machine the account used; permanent.'),
	('chatcmd.ban.param.account', 'enUS', 'account'),
	('chatcmd.ban.param.account.desc', 'enUS', 'Read the name as an account name.'),
	('chatcmd.ban.param.reason', 'enUS', 'reason'),
	('chatcmd.ban.param.reason.desc', 'enUS', 'Why, for GMs only; the player never sees it.'),
	('chatcmd.ban.done.temporary', 'enUS', '{0}: account {1} is suspended for {2} hours (ban {3}).'),
	('chatcmd.ban.done.permanent', 'enUS', '{0}: account {1} is permanently banned (ban {2}).'),
	('chatcmd.ban.done.machine', 'enUS', '{0}: account {1} and its {2} machine(s) are banned (ban {3}).'),
	('chatcmd.ban.fail.not_found', 'enUS', '{0}: no such character or account.'),
	('chatcmd.ban.fail.duration_both', 'enUS', 'Use --hours or --days, not both.'),
	('chatcmd.ban.fail.duration', 'enUS', 'A temporary ban lasts 1 to {0} hours.'),
	('chatcmd.ban.fail.machine_duration', 'enUS', 'A machine ban is permanent: leave out --hours and --days.'),
	('chatcmd.ban.fail.machine_active', 'enUS', '{0}: account {1} already has a machine ban. Use /unban first.'),
	('chatcmd.ban.fail.no_machines', 'enUS', '{0}: account {1} has no recorded machine. Ban it without --machine.'),
	('chatcmd.ban.fail.self', 'enUS', 'You cannot ban your own account.'),
	('chatcmd.unban.desc', 'enUS', 'Lift every active ban on an account. --account reads the name as an account. A note may follow.'),
	('chatcmd.unban.param.player', 'enUS', 'player'),
	('chatcmd.unban.param.player.desc', 'enUS', 'The character (or with --account, the account) to unban.'),
	('chatcmd.unban.param.account', 'enUS', 'account'),
	('chatcmd.unban.param.account.desc', 'enUS', 'Read the name as an account name.'),
	('chatcmd.unban.param.note', 'enUS', 'note'),
	('chatcmd.unban.param.note.desc', 'enUS', 'Why the ban is lifted, for GMs only.'),
	('chatcmd.unban.done', 'enUS', '{0}: account {1}, {2} ban(s) lifted.'),
	('chatcmd.unban.fail.not_found', 'enUS', '{0}: no such character or account.'),
	('chatcmd.unban.fail.none', 'enUS', '{0}: account {1} has no active ban.'),
	('chatcmd.baninfo.desc', 'enUS', 'Show an account''s ban and how many machines it used. --account reads the name as an account.'),
	('chatcmd.baninfo.param.player', 'enUS', 'player'),
	('chatcmd.baninfo.param.player.desc', 'enUS', 'The character (or with --account, the account).'),
	('chatcmd.baninfo.param.account', 'enUS', 'account'),
	('chatcmd.baninfo.param.account.desc', 'enUS', 'Read the name as an account name.'),
	('chatcmd.baninfo.none', 'enUS', '{0}: account {1} has no active ban ({2} earlier).'),
	('chatcmd.baninfo.temporary', 'enUS', '{0}: account {1} suspended until {2} UTC: {3}'),
	('chatcmd.baninfo.permanent', 'enUS', '{0}: account {1} banned: {2}'),
	('chatcmd.baninfo.machine', 'enUS', '{0}: account {1} machine-banned ({2} machines): {3}'),
	('chatcmd.baninfo.fail.not_found', 'enUS', '{0}: no such character or account.');

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(19, 'ban', 50, 'chatcmd.ban.desc', 1),
	(20, 'unban', 50, 'chatcmd.unban.desc', 1),
	(21, 'baninfo', 50, 'chatcmd.baninfo.desc', 1);

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `is_value_optional`, `is_flag_only`, `role_level`, `name_key`, `description_key`) VALUES
	(19, 0, 5, 0, 0, 0, 50, 'chatcmd.ban.param.player', 'chatcmd.ban.param.player.desc'),
	(19, 1, 2, 1, 0, 1, 50, 'chatcmd.ban.param.hours', 'chatcmd.ban.param.hours.desc'),
	(19, 2, 2, 1, 0, 1, 50, 'chatcmd.ban.param.days', 'chatcmd.ban.param.days.desc'),
	(19, 3, 9, 1, 0, 0, 50, 'chatcmd.ban.param.machine', 'chatcmd.ban.param.machine.desc'),
	(19, 4, 9, 1, 0, 0, 50, 'chatcmd.ban.param.account', 'chatcmd.ban.param.account.desc'),
	(19, 5, 4, 0, 0, 0, 50, 'chatcmd.ban.param.reason', 'chatcmd.ban.param.reason.desc'),
	(20, 0, 5, 0, 0, 0, 50, 'chatcmd.unban.param.player', 'chatcmd.unban.param.player.desc'),
	(20, 1, 9, 1, 0, 0, 50, 'chatcmd.unban.param.account', 'chatcmd.unban.param.account.desc'),
	(20, 2, 4, 1, 0, 0, 50, 'chatcmd.unban.param.note', 'chatcmd.unban.param.note.desc'),
	(21, 0, 5, 0, 0, 0, 50, 'chatcmd.baninfo.param.player', 'chatcmd.baninfo.param.player.desc'),
	(21, 1, 9, 1, 0, 0, 50, 'chatcmd.baninfo.param.account', 'chatcmd.baninfo.param.account.desc');
