-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it)
-- HB-0732: boolean chat-command options are now dash flags (-force or --force anywhere after the command; the
-- positional on still works). The two force parameters (/learnspell from 0137, /createitem from 0091) say so in
-- their descriptions. Text only: no row is added, no id changes.
-- Re-running converges: the rows upsert by key.
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.learn_spell.param.force.desc', 'enUS', 'on, -force or --force skips the INT and Spirit requirements; off by default.'),
	('chatcmd.item_create.param.force.desc', 'enUS', 'on, -force or --force fills the bag past its limit, up to half again; off by default.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
