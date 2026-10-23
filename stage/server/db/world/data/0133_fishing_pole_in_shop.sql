-- release: 0.4.0-alpha
-- content sha256: 9aa71c8eacb053d4578ac6e22a2054f2eafc7fc29ad07fa89a25ebf0117b936c
-- (the world content after this file runs: extract_world_seed.py --hash of a fresh
-- baseline + every file up to this one)
-- HB-0715 (user, 2026-10-22: "Marta's shop sells the fishing pole"): closes 0131's OPEN line. Marta (creature 53)
-- runs shop 1 through offering 4101 (kind 2, sort 1), so the pole is one more listing on shop 1: a shop_items row
-- (shop, item, sort_order) and its gold cost in shop_item_costs. The price is the item's items.value, the rule
-- every shop 1 listing follows (0015, 0069; 41 value 10 costs 10, 39 and 38 value 20 cost 20). The pole is value
-- 100 (0120, unchanged since), so it costs 100 gold. Id 372 follows shop_items' last id (371); sort_order 30 follows
-- shop 1's last (29, the dyes). Re-running converges: both rows are merged by their keys.
INSERT INTO `shop_items` (`id`, `shop_id`, `item_id`, `sort_order`) VALUES
	(372, 1, 13, 30)
AS new ON DUPLICATE KEY UPDATE `shop_id` = new.`shop_id`, `item_id` = new.`item_id`, `sort_order` = new.`sort_order`;

INSERT INTO `shop_item_costs` (`shop_item_id`, `currency_item_id`, `amount`) VALUES
	(372, 1, 100)
AS new ON DUPLICATE KEY UPDATE `amount` = new.`amount`;
