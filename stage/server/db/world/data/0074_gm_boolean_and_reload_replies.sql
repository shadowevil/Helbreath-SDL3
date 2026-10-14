-- release: 0.3.0-alpha
-- HB-0529 / HB-0477 test follow-ups: /gm's state parameter (command 1, position 0) is a boolean, value_kind 9 (was 3
-- text_word); its "on|off" label stays. /reload's replies also count the cache resources it reloaded: {2} in .ok, and
-- the refusals move to {3} in .ok_partial.
UPDATE `chat_command_parameters` SET `value_kind` = 9 WHERE `command_id` = 1 AND `position` = 0;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.reload.ok', 'enUS', 'Reloaded {0} group(s) and {2} cache resource(s), applied {1} migration(s)'),
	('chatcmd.reload.ok_partial', 'enUS', 'Reloaded {0} group(s) and {2} cache resource(s), applied {1} migration(s); refused: {3}')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
