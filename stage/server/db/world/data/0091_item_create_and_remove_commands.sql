-- release: 0.3.1-alpha
-- content sha256: bb634aceb5f65c0bd880c04b124960e1fe18d31d29a221a7c99b56b25ad6abda
-- content sha256 (name form): a91f2076feca00d13747fae47131244cdb797aa88248f3c9798ba5f7f84d71ff
-- HB-0593: two Game Master item commands, in the shape of 0085's /spawn. Both are items commands (category 3) gated
-- at role level 50, the Game Master.
--   4 'createitem': an item (value_kind 6 item_ref), an optional amount (2 unsigned_integer, default 1), an optional
--     player (5 player_name, default the caller) and an optional force (9 boolean) that overfills the bag past its
--     limit, up to the 1.5x ceiling.
--   5 'removeitem': a player (5 player_name), an item the player holds (10 held_item_ref, new with this change; the
--     model's value_kind CHECK widens to 10 alongside it) and an optional amount (2, default 1).
-- Message arguments: item_create.ok {0} amount {1} item {2} player; .partial {0} made {1} asked {2} item {3} player;
-- item_remove.ok {0} amount {1} item {2} player; .partial likewise; .fail.player / .fail.full {0} player;
-- .fail.none {0} player {1} item. Re-running converges: every row upserts.

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(4, 'createitem', 50, 'chatcmd.item_create.desc', 3),
	(5, 'removeitem', 50, 'chatcmd.item_remove.desc', 3)
AS new ON DUPLICATE KEY UPDATE `invoker` = new.`invoker`, `role_level` = new.`role_level`, `description_key` = new.`description_key`, `category` = new.`category`;

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `role_level`, `name_key`, `description_key`) VALUES
	(4, 0, 6, 0, 50, 'chatcmd.item_create.param.item', 'chatcmd.item_create.param.item.desc'),
	(4, 1, 2, 1, 50, 'chatcmd.item_create.param.amount', 'chatcmd.item_create.param.amount.desc'),
	(4, 2, 5, 1, 50, 'chatcmd.item_create.param.player', 'chatcmd.item_create.param.player.desc'),
	(4, 3, 9, 1, 50, 'chatcmd.item_create.param.force', 'chatcmd.item_create.param.force.desc'),
	(5, 0, 5, 0, 50, 'chatcmd.item_remove.param.player', 'chatcmd.item_remove.param.player.desc'),
	(5, 1, 10, 0, 50, 'chatcmd.item_remove.param.item', 'chatcmd.item_remove.param.item.desc'),
	(5, 2, 2, 1, 50, 'chatcmd.item_remove.param.amount', 'chatcmd.item_remove.param.amount.desc')
AS new ON DUPLICATE KEY UPDATE `value_kind` = new.`value_kind`, `is_optional` = new.`is_optional`, `role_level` = new.`role_level`, `name_key` = new.`name_key`, `description_key` = new.`description_key`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('chatcmd.item_create.desc', 'enUS', 'Create items in a player''s bag, yours unless you name another.'),
	('chatcmd.item_create.param.item', 'enUS', 'item'),
	('chatcmd.item_create.param.item.desc', 'enUS', 'An item''s id or name.'),
	('chatcmd.item_create.param.amount', 'enUS', 'amount'),
	('chatcmd.item_create.param.amount.desc', 'enUS', 'How many; 1 if left out.'),
	('chatcmd.item_create.param.player', 'enUS', 'player'),
	('chatcmd.item_create.param.player.desc', 'enUS', 'Who receives them; you if left out.'),
	('chatcmd.item_create.param.force', 'enUS', 'force'),
	('chatcmd.item_create.param.force.desc', 'enUS', 'on fills the bag past its limit, up to half again; off by default.'),
	('chatcmd.item_create.ok', 'enUS', 'Created {0} {1} for {2}.'),
	('chatcmd.item_create.fail.item', 'enUS', 'No item has that id or name.'),
	('chatcmd.item_create.fail.ambiguous', 'enUS', 'Several items share that name; use its id.'),
	('chatcmd.item_create.fail.player', 'enUS', '{0} is not in the world.'),
	('chatcmd.item_create.fail.full', 'enUS', '{0}''s bag has no room.'),
	('chatcmd.item_create.partial', 'enUS', 'Created {0} of {1} {2} for {3}; the bag is full.'),
	('chatcmd.item_remove.desc', 'enUS', 'Remove items a player holds.'),
	('chatcmd.item_remove.param.player', 'enUS', 'player'),
	('chatcmd.item_remove.param.player.desc', 'enUS', 'Whose items to remove.'),
	('chatcmd.item_remove.param.item', 'enUS', 'item'),
	('chatcmd.item_remove.param.item.desc', 'enUS', 'An item the player holds, by id or name.'),
	('chatcmd.item_remove.param.amount', 'enUS', 'amount'),
	('chatcmd.item_remove.param.amount.desc', 'enUS', 'How many; 1 if left out.'),
	('chatcmd.item_remove.ok', 'enUS', 'Removed {0} {1} from {2}.'),
	('chatcmd.item_remove.fail.player', 'enUS', '{0} is not in the world.'),
	('chatcmd.item_remove.fail.none', 'enUS', '{0} holds no {1}.'),
	('chatcmd.item_remove.partial', 'enUS', 'Removed {0} {1} from {2}; that was all they held.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
