-- release: 0.0.1-alpha
-- gamedata.db schema v6: the per-character buy-back pool (docs/plans/shop-dialog.md, phase 2c). One row
-- per tracked sale; the pool is capped at 12 per character in code (a 13th sale still sells but is not
-- tracked). gamedata.db is regenerable runtime state, so item_id / account_id / character_id are
-- CROSS-DATABASE references with NO foreign keys - orphan rows after a character delete are acceptable
-- and are simply never served. sold_at is UTC epoch ms; the pool lists newest first.
CREATE TABLE buyback_history (
	id                 INTEGER PRIMARY KEY,
	account_id         INTEGER NOT NULL,           -- player.db accounts(id); cross-db, no FK
	character_id       INTEGER NOT NULL,           -- player.db characters(id); cross-db, no FK
	item_id            INTEGER NOT NULL,           -- world.db items(id); cross-db, validated at load
	quantity           INTEGER NOT NULL DEFAULT 1, -- the sold stack size (bought back whole)
	sale_value         INTEGER NOT NULL,           -- the gold the shop paid; buy-back charges the marked-up price
	current_durability INTEGER NOT NULL DEFAULT -1,-- the sold instance's wear, restored on buy-back (-1 = full)
	sold_at            INTEGER NOT NULL            -- UTC epoch ms
);
CREATE INDEX idx_buyback_history_character ON buyback_history(account_id, character_id);
