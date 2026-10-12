-- release: 0.2.0-alpha
-- HB-0478 phase 1: the chat-command roles. The schema arrives from the model (player_model.cpp): accounts.is_gm_available,
-- character_roles and chat_command_log. Roles are granted only by a row in character_roles written in the database - no command
-- ever grants or changes one - so no rows ship. A migration here is data only, and there is none to carry; this one states the
-- model change in the history and holds a single statement that changes nothing (a role level is never negative, the model's CHECK).
DELETE FROM `character_roles` WHERE `role_level` < 0;
