-- release: 0.3.0-alpha
-- HB-0529: chat commands are grouped in the help list by chat_commands.category (chat_command_category: 0 general,
-- 1 admin, 2 movement, 3 items, 4 social). /gm (id 1) is an admin command; every other command stays general (0).
UPDATE `chat_commands` SET `category` = 1 WHERE `id` = 1;
