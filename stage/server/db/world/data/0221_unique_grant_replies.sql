-- release: 0.4.5-alpha
-- content sha256: 68e1a9223ef56a3e15662e866678e4bc2874393a1dec8604d845e1fb5211e160
-- HB-0843: /createitem replies when an owned uniqueness group caps a GM grant (the reply named a full bag before).
--   fail.unique: {0} player, {1} item, {2} group, {3} limit. partial_unique: {0} made, {1} asked, {2} item, {3} group.
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.item_create.fail.unique', 'enUS', '{0} already holds the most {1} allowed ({2}, {3} owned).'),
	('chatcmd.item_create.partial_unique', 'enUS', 'Created {0} of {1} {2}; {3} allows no more.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
