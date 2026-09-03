-- release: 0.0.1-alpha
-- world.db schema v41: seed the two shipping shops (docs/plans/shop-dialog.md, phase 2b) and price the
-- catalog. Marta (creature 'shopkeeper_weapon') is a plain shopkeeper (buy + sell); Tom (creature 'tom',
-- the smithy) is the blacksmith and the ONLY repair-capable shop (buy + sell + repair).

-- every equippable item wears down (phase 2a user rule: a flat 1000 for now); everything else stays
-- indestructible (max_durability 0).
UPDATE items SET max_durability = 1000 WHERE is_equippable = 1;

-- what the PLAYER pays per unit. Every priced ware costs more than the flat sell_price (100 default), so
-- buying from a shop and selling straight back can never mint gold.
UPDATE items SET buy_price = 180 WHERE item_name = 'dagger';
UPDATE items SET buy_price = 320 WHERE item_name = 'wooden_shield';
UPDATE items SET buy_price = 120 WHERE item_name = 'small_health_potion';
UPDATE items SET buy_price = 120 WHERE item_name = 'shoes';
UPDATE items SET buy_price = 200 WHERE item_name = 'longboots';
UPDATE items SET buy_price = 110 WHERE item_name = 'shirt';
UPDATE items SET buy_price = 130 WHERE item_name = 'trousers';
UPDATE items SET buy_price = 110 WHERE item_name = 'knee_trousers';
UPDATE items SET buy_price = 110 WHERE item_name = 'skirt';
UPDATE items SET buy_price = 105 WHERE item_name = 'meat';
UPDATE items SET buy_price = 105 WHERE item_name = 'bread';
UPDATE items SET buy_price = 450 WHERE item_name = 'cape';
UPDATE items SET buy_price = 380 WHERE item_name = 'wizard_hat';

-- gold IS the currency: never sellable (and the server refuses to sell currency regardless).
UPDATE items SET sell_price = 0 WHERE item_name = 'gold';
-- slime jelly is Marta's free sample: buyable at 0 (the "Free" price display) and worth nothing back, so
-- a free item can never be sold for gold.
UPDATE items SET buy_price = 0, sell_price = 0 WHERE item_name = 'slime_jelly';

INSERT INTO shops (id, internal_name, can_buy, can_sell, can_repair) VALUES
	(1, 'marta_shop', 1, 1, 0),
	(2, 'tom_smithy',  1, 1, 1);

-- Marta's broad general stock (exercises the Buy list's scrolling + filters); Tom's focused smithy stock.
INSERT INTO shop_items (id, shop_id, item_id, sort_order) VALUES
	(101, 1, (SELECT id FROM items WHERE item_name = 'dagger'),              0),
	(102, 1, (SELECT id FROM items WHERE item_name = 'wooden_shield'),       1),
	(103, 1, (SELECT id FROM items WHERE item_name = 'small_health_potion'), 2),
	(104, 1, (SELECT id FROM items WHERE item_name = 'shirt'),               3),
	(105, 1, (SELECT id FROM items WHERE item_name = 'trousers'),            4),
	(106, 1, (SELECT id FROM items WHERE item_name = 'knee_trousers'),       5),
	(107, 1, (SELECT id FROM items WHERE item_name = 'skirt'),               6),
	(108, 1, (SELECT id FROM items WHERE item_name = 'shoes'),               7),
	(109, 1, (SELECT id FROM items WHERE item_name = 'longboots'),           8),
	(110, 1, (SELECT id FROM items WHERE item_name = 'meat'),                9),
	(111, 1, (SELECT id FROM items WHERE item_name = 'bread'),              10),
	(112, 1, (SELECT id FROM items WHERE item_name = 'slime_jelly'),        11),
	(201, 2, (SELECT id FROM items WHERE item_name = 'dagger'),              0),
	(202, 2, (SELECT id FROM items WHERE item_name = 'wooden_shield'),       1),
	(203, 2, (SELECT id FROM items WHERE item_name = 'cape'),                2),
	(204, 2, (SELECT id FROM items WHERE item_name = 'wizard_hat'),          3);

-- the NPC -> shop link: a Shop offering button (kind = offering_kind::shop = 2, ref_id = the shop id)
-- after each keeper's Talk button (sort_order 1). The 0039 trim removed the fake talk-topic shop lines;
-- this is the real thing. Ids continue past the 0038 dialogue block.
INSERT INTO npc_offerings (id, creature_id, kind, ref_id, sort_order) VALUES
	(4101, (SELECT id FROM creatures WHERE internal_name = 'shopkeeper_weapon'), 2, 1, 1),
	(4102, (SELECT id FROM creatures WHERE internal_name = 'tom'),               2, 2, 1);
