-- release: 0.3.0-alpha
-- HB-0521 (user-approved pricing reshape, EXPAND step). A shop pays items.value scaled by shops.buy_rate (per mille,
-- default 1000 = full value, so today's payouts hold), and only for an is_sellable item: none for currency (item_type 4:
-- gold, the Enemy Kill Token), the hero gear 21-34, or an item worth 0. The hero gear is valued 12500. A listing's price
-- is its shop_item_costs rows, gold now one of them (currency 1): each listing's gold row is backfilled from
-- COALESCE(shop_items.gold_price, items.buy_price) where that is above 0 (the knights' 25000 beside their 25 tokens).
-- buy_price and gold_price stay this release and are dropped by a later one (expand/contract).
UPDATE `items` SET `is_sellable` = 0 WHERE `item_type` = 4 OR `id` BETWEEN 21 AND 34 OR `value` = 0;
UPDATE `items` SET `value` = 12500 WHERE `id` BETWEEN 21 AND 34;
INSERT INTO `shop_item_costs` (`shop_item_id`, `currency_item_id`, `amount`)
SELECT `gold`.`shop_item_id`, 1, `gold`.`amount`
FROM (SELECT `shop_items`.`id` AS `shop_item_id`, COALESCE(`shop_items`.`gold_price`, `items`.`buy_price`) AS `amount`
	FROM `shop_items` JOIN `items` ON `items`.`id` = `shop_items`.`item_id`) AS `gold`
WHERE `gold`.`amount` > 0
ON DUPLICATE KEY UPDATE `amount` = `gold`.`amount`;
