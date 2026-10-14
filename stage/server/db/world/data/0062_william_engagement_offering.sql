-- release: 0.3.0-alpha
-- HB-0519: William (creature 60), the City Hall Officer, also switches a citizen between Civilian and Combatant:
-- npc_offerings kind 7 engagement, which names no talk node, shop or spell shop. After citizenship (3961, sort 1).
INSERT INTO `npc_offerings` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `sort_order`) VALUES
	(3962, 60, 7, NULL, NULL, NULL, 2)
AS new ON DUPLICATE KEY UPDATE `creature_id` = new.`creature_id`, `kind` = new.`kind`, `talk_node_id` = new.`talk_node_id`,
`shop_id` = new.`shop_id`, `spell_shop_id` = new.`spell_shop_id`, `sort_order` = new.`sort_order`;
