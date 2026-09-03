-- release: 0.0.1-alpha
-- world.db schema v40: shop data model (docs/plans/shop-dialog.md, phase 2b) + item pricing/durability
-- columns (phase 2a). Rules: sell_price 0 = not sellable (what the SHOP pays the player); buy_price -1 =
-- not buyable, 0 = free, > 0 = priced (what the PLAYER pays the shop); max_durability 0 = indestructible
-- (consumables/resources/currency) - equippables are seeded to 1000 in 0041.
ALTER TABLE items ADD COLUMN sell_price INTEGER NOT NULL DEFAULT 100;
ALTER TABLE items ADD COLUMN buy_price INTEGER NOT NULL DEFAULT -1;
ALTER TABLE items ADD COLUMN max_durability INTEGER NOT NULL DEFAULT 0;

-- one shop = one capability set (which tabs the client shows). An NPC links to a shop through an
-- npc_offerings row with kind = offering_kind::shop (2) and ref_id = the shop id (the same polymorphic
-- ref_id a talk offering uses for its entry node). internal_name is logs/authoring only - the window
-- title is client chrome, never this string.
CREATE TABLE shops (
	id            INTEGER PRIMARY KEY,
	internal_name TEXT NOT NULL,
	can_buy       INTEGER NOT NULL DEFAULT 1, -- the shop SELLS wares to the player (the Buy tab)
	can_sell      INTEGER NOT NULL DEFAULT 1, -- the shop BUYS the player's items (the Sell tab)
	can_repair    INTEGER NOT NULL DEFAULT 0  -- the shop repairs damaged gear (the Repair tab)
);

-- the buyable listing per shop; the unit price comes from items.buy_price (a per-shop price override is
-- a future column here, not a v1 need).
CREATE TABLE shop_items (
	id         INTEGER PRIMARY KEY,
	shop_id    INTEGER NOT NULL REFERENCES shops(id) ON DELETE CASCADE,
	item_id    INTEGER NOT NULL REFERENCES items(id),
	sort_order INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX idx_shop_items_shop ON shop_items(shop_id);
