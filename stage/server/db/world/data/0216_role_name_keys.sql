-- release: 0.4.5-alpha
-- HB-0575: the role name keys role.player / role.admin / role.gm are two-part, and the boot's key-shape check
--   (<identifier>.<entity>.<field>) logged them. They become role.<x>.name (the shape the cache test already uses,
--   role.gm.name). Only roles.name_key points at them; no code reads the key (the server reads roles.role_level only).
-- localization: the one existing row, role.gm, is renamed (role.player / role.admin never had a world row; their
--   names are the client's, and a client lang rename is listed for the PM). roles.name_key follows.
-- Insert order: new localization row, roles repointed, old localization row removed.

INSERT INTO `localization` (`key`, `locale`, `text`)
SELECT 'role.gm.name', `locale`, `text` FROM `localization` WHERE `key` = 'role.gm';

UPDATE `roles` SET `name_key` = 'role.player.name' WHERE `name_key` = 'role.player';
UPDATE `roles` SET `name_key` = 'role.admin.name' WHERE `name_key` = 'role.admin';
UPDATE `roles` SET `name_key` = 'role.gm.name' WHERE `name_key` = 'role.gm';

DELETE FROM `localization` WHERE `key` = 'role.gm';
