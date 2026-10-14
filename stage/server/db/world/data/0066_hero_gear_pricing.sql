-- release: 0.3.0-alpha
-- HB-0520 / HB-0506 (user, 2026-10-13): the hero gear (items 21-34) is bought only from its town's knight, for
-- 25000 gold AND 25 Enemy Kill Tokens together (0065's cost rows), and sells for nothing (sell_price 1000 -> 0).
-- buy_price stays -1, not for sale: every other shop is closed to it, and the knights' listings set their own gold.
UPDATE `items` SET `sell_price` = 0 WHERE `id` BETWEEN 21 AND 34;
UPDATE `shop_items` SET `gold_price` = 25000 WHERE `shop_id` IN (4, 5);
