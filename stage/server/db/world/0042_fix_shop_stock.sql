-- release: 0.0.1-alpha
-- world.db schema v42: correct the shop stock + item price rules to the authored intent (0041 seeded a
-- placeholder mix). Marta (shop 1) sells consumables + clothing; Tom (shop 2, the blacksmith) sells the
-- weapon + shield. Food is buyable from Marta but NOT sellable back to a shop, and slime jelly is a
-- sellable drop no shop stocks (buy-back still works off whatever it sold for).

-- slime jelly: a droppable resource the player can SELL but no shop stocks. buy_price -1 = not buyable
-- (0041 had made it a free sample); sell_price back to the sellable default so it is worth gold.
UPDATE items SET buy_price = -1, sell_price = 100 WHERE item_name = 'slime_jelly';

-- Consumable food (item_type consumable = 3, item_sub_type food = 7) cannot be sold to a shop, only bought
-- (Meat / Bread stay in Marta's stock). sell_price 0 = the Sell tab + the server both refuse it.
UPDATE items SET sell_price = 0 WHERE item_type = 3 AND item_sub_type = 7;

-- re-author both shops' listings from scratch.
DELETE FROM shop_items;
INSERT INTO shop_items (id, shop_id, item_id, sort_order) VALUES
	-- Marta (shop 1): Small Health Potion, Shirt, Trousers, Knee Trousers, Skirt, Shoes, Longboots, Cape,
	-- Wizard Hat, Meat, Bread
	(101, 1, (SELECT id FROM items WHERE item_name = 'small_health_potion'), 0),
	(102, 1, (SELECT id FROM items WHERE item_name = 'shirt'),               1),
	(103, 1, (SELECT id FROM items WHERE item_name = 'trousers'),            2),
	(104, 1, (SELECT id FROM items WHERE item_name = 'knee_trousers'),       3),
	(105, 1, (SELECT id FROM items WHERE item_name = 'skirt'),               4),
	(106, 1, (SELECT id FROM items WHERE item_name = 'shoes'),               5),
	(107, 1, (SELECT id FROM items WHERE item_name = 'longboots'),           6),
	(108, 1, (SELECT id FROM items WHERE item_name = 'cape'),                7),
	(109, 1, (SELECT id FROM items WHERE item_name = 'wizard_hat'),          8),
	(110, 1, (SELECT id FROM items WHERE item_name = 'meat'),                9),
	(111, 1, (SELECT id FROM items WHERE item_name = 'bread'),              10),
	-- Tom (shop 2, blacksmith): Dagger, Wooden Shield
	(201, 2, (SELECT id FROM items WHERE item_name = 'dagger'),              0),
	(202, 2, (SELECT id FROM items WHERE item_name = 'wooden_shield'),       1);
