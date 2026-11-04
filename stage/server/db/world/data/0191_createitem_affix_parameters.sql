-- release: 0.4.5-alpha
-- HB-0840: /createitem places or rolls an item affix. Two new parameters of chat command 4 (item_create), role 50 as the command,
--   after 0 item, 1 amount, 2 player, 3 force: 4 store (--store alone = the item's own affix store, --store <id> = that store) and
--   5 affix (--affix <id or internal name>, an item_ref-shaped reference). Affixes are FIXED (user rule, 2026-11-03), so --affix
--   takes no values and there is no tier. Each binds only as its --flag; --store may stand without its value. --store and --affix
--   are never given together (the command's check). Contract: .claude/design/plans/item_affixes_contracts.md sect. F.5, S.8 and E.14;
--   the parser change is W.11 (deployed with the client).
-- Rows the schema models carry: chat_command_parameters.is_value_optional, is_flag_only.
-- New magic values: is_value_optional 1 = --<name> may stand without its value; is_flag_only 1 = bound only as --<name>, never by a
--   plain word.
-- Adds the parameter names and descriptions and the command's affix notices (enUS); the args are raw internal names, as the existing
--   notices. Every row upserts by its key: a re-run would put each row back to these values, undoing any tuning. A migration runs
--   once, so it never re-runs.
INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `is_value_optional`, `is_flag_only`, `role_level`, `name_key`, `description_key`) VALUES
	(4, 4, 2, 1, 1, 1, 50, 'chatcmd.item_create.param.store', 'chatcmd.item_create.param.store.desc'),
	(4, 5, 6, 1, 0, 1, 50, 'chatcmd.item_create.param.affix', 'chatcmd.item_create.param.affix.desc')
AS new ON DUPLICATE KEY UPDATE `value_kind` = new.`value_kind`, `is_optional` = new.`is_optional`, `is_value_optional` = new.`is_value_optional`,
	`is_flag_only` = new.`is_flag_only`, `role_level` = new.`role_level`, `name_key` = new.`name_key`, `description_key` = new.`description_key`;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.item_create.param.store', 'enUS', 'store'),
	('chatcmd.item_create.param.store.desc', 'enUS', '--store rolls an affix from the item''s own store, --store <id> from that store; no roll if left out. Put an amount before it.'),
	('chatcmd.item_create.param.affix', 'enUS', 'affix'),
	('chatcmd.item_create.param.affix.desc', 'enUS', '--affix <affix> places that affix, by id or name. Not with --store.'),
	('chatcmd.item_create.fail.store_and_affix', 'enUS', 'Use --store or --affix, not both.'),
	('chatcmd.item_create.fail.item_class', 'enUS', '{0} is not a weapon, armor or shield, so it cannot carry an affix.'),
	('chatcmd.item_create.fail.no_store', 'enUS', '{0} has no affix store. Name one: --store <id>.'),
	('chatcmd.item_create.fail.store', 'enUS', '{0} is not an affix store.'),
	('chatcmd.item_create.fail.store_item', 'enUS', 'No affix in store {0} can go on {1}.'),
	('chatcmd.item_create.fail.affix', 'enUS', '{0} is not an affix.'),
	('chatcmd.item_create.fail.affix_item', 'enUS', '{0} cannot go on {1}.'),
	('chatcmd.item_create.ok_affix', 'enUS', 'Created {0} {1} ({2}) for {3}.'),
	('chatcmd.item_create.ok_no_affix', 'enUS', 'Created {0} {1} for {2}; no affix rolled.'),
	('chatcmd.item_create.ok_store', 'enUS', 'Created {0} {1} for {3}; {2} rolled an affix.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
