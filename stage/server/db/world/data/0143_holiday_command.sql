-- release: 0.4.5-alpha
-- HB-0751: the Game Master command /holiday, admin category 1, role level 50, no dev_only gate, in the shape of 0137.
--   16 'holiday': holiday (3 text_word: none, christmas, easter, halloween, carnival or day_of_dead), optional;
--                 auto (9 boolean, written --auto), optional.
-- With a holiday it forces that holiday server-wide; --auto returns to the date schedule; bare, it reports the holiday
-- in force. A holiday together with --auto is refused.
-- Message arguments: holiday.ok {0} tag; .ok_auto {0} tag now in force; .status.forced / .status.scheduled {0} tag;
-- .fail.unknown {0} typed text; .fail.both none.
-- Re-running converges: every row upserts.

-- 1. the command
INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(16, 'holiday', 50, 'chatcmd.holiday.desc', 1)
AS new ON DUPLICATE KEY UPDATE `invoker` = new.`invoker`, `role_level` = new.`role_level`, `description_key` = new.`description_key`, `category` = new.`category`;

-- 2. its parameters
INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `role_level`, `name_key`, `description_key`) VALUES
	(16, 0, 3, 1, 50, 'chatcmd.holiday.param.holiday', 'chatcmd.holiday.param.holiday.desc'),
	(16, 1, 9, 1, 50, 'chatcmd.holiday.param.auto', 'chatcmd.holiday.param.auto.desc')
AS new ON DUPLICATE KEY UPDATE `value_kind` = new.`value_kind`, `is_optional` = new.`is_optional`, `role_level` = new.`role_level`, `name_key` = new.`name_key`, `description_key` = new.`description_key`;

-- 3. localization
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.holiday.desc', 'enUS', 'Force a holiday for the whole server, return to the date schedule with --auto, or name the holiday in force.'),
	('chatcmd.holiday.param.holiday', 'enUS', 'holiday'),
	('chatcmd.holiday.param.holiday.desc', 'enUS', 'none, christmas, easter, halloween, carnival or day_of_dead; leave it out to see the holiday in force.'),
	('chatcmd.holiday.param.auto', 'enUS', '--auto'),
	('chatcmd.holiday.param.auto.desc', 'enUS', '--auto returns to the holiday schedule; it cannot be combined with a holiday.'),
	('chatcmd.holiday.ok', 'enUS', 'Holiday forced to {0}.'),
	('chatcmd.holiday.ok_auto', 'enUS', 'Back on the holiday schedule; {0} is in force.'),
	('chatcmd.holiday.status.forced', 'enUS', 'Holiday forced to {0}.'),
	('chatcmd.holiday.status.scheduled', 'enUS', 'On the holiday schedule; {0} is in force.'),
	('chatcmd.holiday.fail.unknown', 'enUS', '{0} is not a holiday.'),
	('chatcmd.holiday.fail.both', 'enUS', 'Name a holiday or use --auto, not both.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
