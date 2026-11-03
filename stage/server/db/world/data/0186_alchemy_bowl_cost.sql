-- release: 0.4.5-alpha
-- HB-0834: Marta's shop row 373 (the alchemy bowl, item 267, shop 1) went in with 0184 but had no shop_item_costs row, so
--   the load dropped the listing ("listing 373 (item 267) has no cost row") and the bowl could not be bought. This adds its
--   gold cost: 100 gold (currency 1), the bowl's items.value, the rule every shop 1 listing follows (0069, 0133).
-- Guarded: the cost goes in only while listing 373 is shop 1 / item 267 (a foreign 373 gets no cost row), and only when the
--   listing has no cost in that currency yet, so a re-run adds nothing.
INSERT INTO `shop_item_costs` (`shop_item_id`, `currency_item_id`, `amount`)
SELECT `shop_item_id`, `currency_item_id`, `amount` FROM (VALUES
		ROW(373, 1, 100)
) AS `new` (`shop_item_id`, `currency_item_id`, `amount`)
WHERE EXISTS (SELECT 1 FROM `shop_items` AS `s` WHERE `s`.`id` <=> `new`.`shop_item_id` AND `s`.`shop_id` = 1 AND `s`.`item_id` = 267)
	AND NOT EXISTS (SELECT 1 FROM `shop_item_costs` AS `o` WHERE `o`.`shop_item_id` <=> `new`.`shop_item_id` AND `o`.`currency_item_id` <=> `new`.`currency_item_id`);
