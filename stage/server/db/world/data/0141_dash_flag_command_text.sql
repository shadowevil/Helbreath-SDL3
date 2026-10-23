-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it)
-- HB-0734: chat command switches are --flags only (--on / --off, --force, --modifiers), and a value can be
-- named (--player <name>, --amount <n>) or given in order. The parameter and command descriptions say so.
-- Text only: eighteen localization rows are updated; no keys are added, no ids change.
-- Re-running converges: the rows upsert by key.
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.gm.desc', 'enUS', 'Turn GM mode on or off with --on or --off.'),
	('chatcmd.gm.param.state', 'enUS', '--on|--off'),
	('chatcmd.gm.param.state.desc', 'enUS', '--on or --off; leave it out to toggle.'),
	('chatcmd.god.desc', 'enUS', 'Turn god mode on or off with --on or --off: no damage of any kind, and no creature attacks you.'),
	('chatcmd.god.param.state', 'enUS', '--on|--off'),
	('chatcmd.god.param.state.desc', 'enUS', '--on or --off; leave it out to toggle.'),
	('chatcmd.teleport.param.state', 'enUS', '--on|--off'),
	('chatcmd.teleport.param.state.desc', 'enUS', '--on or --off turns middle-click teleport on or off; leave it out to toggle.'),
	('chatcmd.creature_spawn.param.modifiers.desc', 'enUS', '--modifiers (or --on) lets each roll a modifier; off by default.'),
	('chatcmd.item_create.param.force.desc', 'enUS', '--force fills the bag past its limit, up to half again; off by default.'),
	('chatcmd.learn_spell.param.force.desc', 'enUS', '--force skips the INT and Spirit requirements; off by default.'),
	('chatcmd.item_create.param.player.desc', 'enUS', 'Who receives them, in order or as --player <name>; you if left out.'),
	('chatcmd.learn_spell.param.player.desc', 'enUS', 'Who learns it, in order or as --player <name>; you if left out.'),
	('chatcmd.forget_spell.param.player.desc', 'enUS', 'Who forgets it, in order or as --player <name>; you if left out.'),
	('chatcmd.set_level.param.player.desc', 'enUS', 'Whose level, in order or as --player <name>; you if left out.'),
	('chatcmd.set_stats.param.player.desc', 'enUS', 'Whose stats, in order or as --player <name>; you if left out.'),
	('chatcmd.item_create.param.amount.desc', 'enUS', 'How many, in order or as --amount <n>; 1 if left out.'),
	('chatcmd.item_remove.param.amount.desc', 'enUS', 'How many, in order or as --amount <n>; 1 if left out.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
