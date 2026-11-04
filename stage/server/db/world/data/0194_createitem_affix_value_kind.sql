-- release: 0.4.5-alpha
-- HB-0840: /createitem --affix takes the new chat value kind 11 affix_ref (an affix id or internal name; its dropdown lists
--   the affixes, and whether the affix exists is the command's check against the affix catalog). 0191 seeded the parameter
--   (command 4 item_create, position 5) as 6 item_ref, the same word shape, so its dropdown listed items.
-- Rows the schema models carry: the chat_command_parameters.value_kind CHECK widened to 1..11 (the 1..10 range retired).
-- New magic value: chat_command_parameters.value_kind 11 = affix_ref (hb::shared::game::chat_value_kind).
-- Guarded on 0191's value, so a value tuned live since is left alone and a re-run changes nothing.

UPDATE `chat_command_parameters` SET `value_kind` = 11 WHERE `command_id` = 4 AND `position` = 5 AND `value_kind` = 6;
