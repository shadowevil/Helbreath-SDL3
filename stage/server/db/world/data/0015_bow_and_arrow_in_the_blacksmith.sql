-- release: 0.1.2-alpha
-- content sha256: 95b7e80e613638fb9bbf03bcb82a2fc7b5caaa4ef679526d8e2b9869f3ef1f9c
-- content sha256 (name form): d280ad85fddb4e369629a1631c58d610b532a11cae0af2781c5b6cf64215edb9
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0375: the Long Bow (item 17) and the Arrow (item 18), both added by 0014, go on sale at the blacksmith,
-- shop 2 tom_smithy, whose stock was the dagger (201) and the wooden shield (202). A listing is only
-- (shop, item, sort_order): the price is the item's buy_price (200 for the bow, 1 gold an arrow), and the
-- most one Buy may ask for is the server-wide shop.max_buy_quantity, not a column here. Ids 203 and 204
-- follow shop 2's ids (shop 1 uses 101-111, shop 2 201-202); sort_order 2 and 3 put them after the two
-- weapons, the bow before its arrows.
INSERT INTO `shop_items` (`id`, `shop_id`, `item_id`, `sort_order`) VALUES
	(203, 2, 17, 2),
	(204, 2, 18, 3);
