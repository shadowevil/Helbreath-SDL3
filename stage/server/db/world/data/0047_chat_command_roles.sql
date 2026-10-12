-- release: 0.2.0-alpha
-- content sha256: 72a21fc8ceefdece2fd2a0ed5ea4894adabba7ccae8146b8924424e7e37bad2b
-- content sha256 (name form): 93cea70b3da0d8ca47dbc0f6b83ddb3052ebbb8a73df06ea85f44146d8feb27f
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0478 phase 1: the chat-command tables (roles, chat_commands, chat_command_parameters) arrive from the model, and this seeds
-- the two roles. A role is a numeric level; 0 is a player, 100 an admin, with room between. Roles are granted only by editing
-- hb_player.character_roles in the database - no command ever grants or changes one. No command or parameter rows: each command
-- ships with its own migration. The name_key values are localization keys (strings resource loc_chat_command).
INSERT INTO `roles` (`id`, `role_level`, `name_key`) VALUES
	(1, 0, 'role.player'),
	(2, 100, 'role.admin')
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `role_level` = new.`role_level`, `name_key` = new.`name_key`;
