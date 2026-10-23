-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it)
-- HB-0732: four Game Master commands, admin category 1, role level 50, no dev_only gate, in the shape of 0129 /god and
-- 0091 /createitem.
--   12 'setlevel':    level (2 unsigned), optional player (5 player_name, default the caller).
--   13 'setstats':    str vit dex int mag spi agi (2 unsigned, positions 0..6), optional player (5) at position 7.
--   14 'learnspell':  spell (3 text_word: a spell's id or name, or the word `all` the server reserves for every spell),
--                     optional player (5), optional force (9 boolean; on skips the INT and Spirit requirements).
--   15 'forgetspell': spell (3 text_word: a spell's id or name), optional player (5).
-- No spell may carry the internal name `all`.
-- Message arguments: set_level.ok {0} player {1} level; .capped {0} player {1} level {2} asked; .reset {0} player
-- {1} level; .capped_reset {0} player {1} level {2} asked; set_stats.ok {0} player; .fail.budget {0} spent {1} earned {2} level needed; learn_spell.ok {0} player
-- {1} spell; .ok_all {0} player {1} count; .fail.known {0} player {1} spell; .fail.int / .fail.spirit {0} player
-- {1} required {2} spell; .fail.none {0} player; forget_spell.ok / .fail.unknown {0} player {1} spell; every
-- .fail.player {0} player.
-- Re-running converges: every row upserts.

-- 1. the commands
INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(12, 'setlevel', 50, 'chatcmd.set_level.desc', 1),
	(13, 'setstats', 50, 'chatcmd.set_stats.desc', 1),
	(14, 'learnspell', 50, 'chatcmd.learn_spell.desc', 1),
	(15, 'forgetspell', 50, 'chatcmd.forget_spell.desc', 1)
AS new ON DUPLICATE KEY UPDATE `invoker` = new.`invoker`, `role_level` = new.`role_level`, `description_key` = new.`description_key`, `category` = new.`category`;

-- 2. their parameters
INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `role_level`, `name_key`, `description_key`) VALUES
	(12, 0, 2, 0, 50, 'chatcmd.set_level.param.level', 'chatcmd.set_level.param.level.desc'),
	(12, 1, 5, 1, 50, 'chatcmd.set_level.param.player', 'chatcmd.set_level.param.player.desc'),
	(13, 0, 2, 0, 50, 'chatcmd.set_stats.param.str', 'chatcmd.set_stats.param.str.desc'),
	(13, 1, 2, 0, 50, 'chatcmd.set_stats.param.vit', 'chatcmd.set_stats.param.vit.desc'),
	(13, 2, 2, 0, 50, 'chatcmd.set_stats.param.dex', 'chatcmd.set_stats.param.dex.desc'),
	(13, 3, 2, 0, 50, 'chatcmd.set_stats.param.int', 'chatcmd.set_stats.param.int.desc'),
	(13, 4, 2, 0, 50, 'chatcmd.set_stats.param.mag', 'chatcmd.set_stats.param.mag.desc'),
	(13, 5, 2, 0, 50, 'chatcmd.set_stats.param.spi', 'chatcmd.set_stats.param.spi.desc'),
	(13, 6, 2, 0, 50, 'chatcmd.set_stats.param.agi', 'chatcmd.set_stats.param.agi.desc'),
	(13, 7, 5, 1, 50, 'chatcmd.set_stats.param.player', 'chatcmd.set_stats.param.player.desc'),
	(14, 0, 3, 0, 50, 'chatcmd.learn_spell.param.spell', 'chatcmd.learn_spell.param.spell.desc'),
	(14, 1, 5, 1, 50, 'chatcmd.learn_spell.param.player', 'chatcmd.learn_spell.param.player.desc'),
	(14, 2, 9, 1, 50, 'chatcmd.learn_spell.param.force', 'chatcmd.learn_spell.param.force.desc'),
	(15, 0, 3, 0, 50, 'chatcmd.forget_spell.param.spell', 'chatcmd.forget_spell.param.spell.desc'),
	(15, 1, 5, 1, 50, 'chatcmd.forget_spell.param.player', 'chatcmd.forget_spell.param.player.desc')
AS new ON DUPLICATE KEY UPDATE `value_kind` = new.`value_kind`, `is_optional` = new.`is_optional`, `role_level` = new.`role_level`, `name_key` = new.`name_key`, `description_key` = new.`description_key`;

-- 3. localization
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.set_level.desc', 'enUS', 'Set a player''s level, yours unless you name another; capped where play caps it.'),
	('chatcmd.set_level.param.level', 'enUS', 'level'),
	('chatcmd.set_level.param.level.desc', 'enUS', 'The level to set; above the cap it sets the cap.'),
	('chatcmd.set_level.param.player', 'enUS', 'player'),
	('chatcmd.set_level.param.player.desc', 'enUS', 'Whose level; you if left out.'),
	('chatcmd.set_level.ok', 'enUS', 'Set {0} to level {1}.'),
	('chatcmd.set_level.capped', 'enUS', 'Set {0} to level {1}, the most they can hold ({2} asked).'),
	('chatcmd.set_level.reset', 'enUS', 'Set {0} to level {1}; their stats did not fit and went back to 10, every point unspent.'),
	('chatcmd.set_level.capped_reset', 'enUS', 'Set {0} to level {1}, the most they can hold ({2} asked); their stats did not fit and went back to 10, every point unspent.'),
	('chatcmd.set_level.fail.player', 'enUS', '{0} is not in the world.'),
	('chatcmd.set_stats.desc', 'enUS', 'Set all seven stats of a player, yours unless you name another.'),
	('chatcmd.set_stats.param.str', 'enUS', 'str'),
	('chatcmd.set_stats.param.str.desc', 'enUS', 'Strength, 10 to the stat cap.'),
	('chatcmd.set_stats.param.vit', 'enUS', 'vit'),
	('chatcmd.set_stats.param.vit.desc', 'enUS', 'Vitality, 10 to the stat cap.'),
	('chatcmd.set_stats.param.dex', 'enUS', 'dex'),
	('chatcmd.set_stats.param.dex.desc', 'enUS', 'Dexterity, 10 to the stat cap.'),
	('chatcmd.set_stats.param.int', 'enUS', 'int'),
	('chatcmd.set_stats.param.int.desc', 'enUS', 'Intelligence, 10 to the stat cap.'),
	('chatcmd.set_stats.param.mag', 'enUS', 'mag'),
	('chatcmd.set_stats.param.mag.desc', 'enUS', 'Magic, 10 to the stat cap.'),
	('chatcmd.set_stats.param.spi', 'enUS', 'spi'),
	('chatcmd.set_stats.param.spi.desc', 'enUS', 'Spirit, 10 to the stat cap.'),
	('chatcmd.set_stats.param.agi', 'enUS', 'agi'),
	('chatcmd.set_stats.param.agi.desc', 'enUS', 'Agility, 10 to the stat cap.'),
	('chatcmd.set_stats.param.player', 'enUS', 'player'),
	('chatcmd.set_stats.param.player.desc', 'enUS', 'Whose stats; you if left out.'),
	('chatcmd.set_stats.ok', 'enUS', 'Set {0}''s stats.'),
	('chatcmd.set_stats.fail.budget', 'enUS', 'That build spends {0} points; level {2} is needed, and the player''s level earns {1}.'),
	('chatcmd.set_stats.fail.player', 'enUS', '{0} is not in the world.'),
	('chatcmd.learn_spell.desc', 'enUS', 'Teach a player a spell, or all of them, yours unless you name another.'),
	('chatcmd.learn_spell.param.spell', 'enUS', 'spell'),
	('chatcmd.learn_spell.param.spell.desc', 'enUS', 'A spell''s id or name, or all.'),
	('chatcmd.learn_spell.param.player', 'enUS', 'player'),
	('chatcmd.learn_spell.param.player.desc', 'enUS', 'Who learns it; you if left out.'),
	('chatcmd.learn_spell.param.force', 'enUS', 'force'),
	('chatcmd.learn_spell.param.force.desc', 'enUS', 'on skips the INT and Spirit requirements; off by default.'),
	('chatcmd.learn_spell.ok', 'enUS', 'Taught {0} {1}.'),
	('chatcmd.learn_spell.ok_all', 'enUS', 'Taught {0} {1} spell(s).'),
	('chatcmd.learn_spell.fail.spell', 'enUS', 'No spell has that id or name.'),
	('chatcmd.learn_spell.fail.known', 'enUS', '{0} already knows {1}.'),
	('chatcmd.learn_spell.fail.int', 'enUS', '{0} needs {1} INT for {2}.'),
	('chatcmd.learn_spell.fail.spirit', 'enUS', '{0} needs {1} Spirit for {2}.'),
	('chatcmd.learn_spell.fail.none', 'enUS', '{0} meets no spell they do not already know.'),
	('chatcmd.learn_spell.fail.player', 'enUS', '{0} is not in the world.'),
	('chatcmd.forget_spell.desc', 'enUS', 'Make a player forget a spell, yours unless you name another.'),
	('chatcmd.forget_spell.param.spell', 'enUS', 'spell'),
	('chatcmd.forget_spell.param.spell.desc', 'enUS', 'A spell''s id or name.'),
	('chatcmd.forget_spell.param.player', 'enUS', 'player'),
	('chatcmd.forget_spell.param.player.desc', 'enUS', 'Who forgets it; you if left out.'),
	('chatcmd.forget_spell.ok', 'enUS', '{0} forgot {1}.'),
	('chatcmd.forget_spell.fail.spell', 'enUS', 'No spell has that id or name.'),
	('chatcmd.forget_spell.fail.unknown', 'enUS', '{0} does not know {1}.'),
	('chatcmd.forget_spell.fail.player', 'enUS', '{0} is not in the world.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
