-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it)
-- HB-0733: /forgetspell all [player] clears the whole learned spell book in one save. Its replies and the
-- spell parameter description say so. Argument orders: ok_all {0} player, {1} count; fail.none {0} player.
-- Text only: two localization rows are added (ok_all, fail.none) and one updated; no id changes.
-- Re-running converges: the rows upsert by key.
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.forget_spell.ok_all', 'enUS', '{0} forgot {1} spell(s).'),
	('chatcmd.forget_spell.fail.none', 'enUS', '{0} knows no spells.'),
	('chatcmd.forget_spell.param.spell.desc', 'enUS', 'A spell''s id or name, or all.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
