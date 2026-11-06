-- release: 0.4.5-alpha
-- HB-0883: Blizzard's description follows the impact rework (user approved the text, 2026-11-05).
--   It no longer claims damage to everything in the line.

UPDATE `localization` SET `text` = 'Shards of ice rain down in a line from where you stand to the aim, then on the aim itself, {damage_min} to {damage_max} damage to each target they strike, with lesser damage to those beside them. Every strike chills.'
	WHERE `key` = 'spell.blizzard.description' AND `locale` = 'enUS';
