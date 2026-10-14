-- release: 0.3.0-alpha
-- HB-0520 / HB-0506: the city hall knights sell their town's hero gear for Enemy Kill Tokens. Shops 4
-- aresden_knight_shop and 5 elvine_knight_shop buy-only (can_buy 1, can_sell 0, can_repair 0): Aresden lists items
-- 21-33 odd, Elvine 22-34 even, each at gold_price 0 plus one shop_item_costs row of 25 enemy_kill_token (item 68).
-- Each knight's shop offering (kind 2) follows his talk offering.
INSERT INTO `shops` (`id`, `internal_name`, `can_buy`, `can_sell`, `can_repair`) VALUES
	(4, 'aresden_knight_shop', 1, 0, 0),
	(5, 'elvine_knight_shop', 1, 0, 0)
AS new ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`, `can_buy` = new.`can_buy`, `can_sell` = new.`can_sell`,
`can_repair` = new.`can_repair`;
INSERT INTO `shop_items` (`id`, `shop_id`, `item_id`, `gold_price`, `sort_order`) VALUES
	(302, 4, 21, 0, 0),
	(303, 4, 23, 0, 1),
	(304, 4, 25, 0, 2),
	(305, 4, 27, 0, 3),
	(306, 4, 29, 0, 4),
	(307, 4, 31, 0, 5),
	(308, 4, 33, 0, 6),
	(309, 5, 22, 0, 0),
	(310, 5, 24, 0, 1),
	(311, 5, 26, 0, 2),
	(312, 5, 28, 0, 3),
	(313, 5, 30, 0, 4),
	(314, 5, 32, 0, 5),
	(315, 5, 34, 0, 6)
AS new ON DUPLICATE KEY UPDATE `shop_id` = new.`shop_id`, `item_id` = new.`item_id`, `gold_price` = new.`gold_price`,
`sort_order` = new.`sort_order`;
INSERT INTO `shop_item_costs` (`shop_item_id`, `currency_item_id`, `amount`) VALUES
	(302, 68, 25),
	(303, 68, 25),
	(304, 68, 25),
	(305, 68, 25),
	(306, 68, 25),
	(307, 68, 25),
	(308, 68, 25),
	(309, 68, 25),
	(310, 68, 25),
	(311, 68, 25),
	(312, 68, 25),
	(313, 68, 25),
	(314, 68, 25),
	(315, 68, 25)
AS new ON DUPLICATE KEY UPDATE `amount` = new.`amount`;
INSERT INTO `npc_offerings` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `sort_order`) VALUES
	(4106, 102, 2, NULL, 4, NULL, 1),
	(4107, 103, 2, NULL, 5, NULL, 1)
AS new ON DUPLICATE KEY UPDATE `creature_id` = new.`creature_id`, `kind` = new.`kind`, `talk_node_id` = new.`talk_node_id`,
`shop_id` = new.`shop_id`, `spell_shop_id` = new.`spell_shop_id`, `sort_order` = new.`sort_order`;
