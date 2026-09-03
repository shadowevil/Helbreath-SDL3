-- release: 0.0.1-alpha
-- player.db schema v8: player-owned item instances (inventory / equipped / storage).
-- One row per item instance a player owns. Follows the per-character sub-table convention from
-- 0002_characters.sql (ON DELETE CASCADE) so deleting a character removes the items they carry.
-- DEVIATION from that convention: character_id is NULLABLE here. character_id IS NULL = account-wide
-- storage (the eventual shared-bank feature, owned by the account and surviving character deletion);
-- a non-null character_id is the owning character. account_id is always the owning account.
-- item_id points at world.db items(id) - a CROSS-DATABASE reference, so it is NOT a foreign key. The
-- server validates it at load: an unknown id keeps the row, is not served to the player, and is warned.
-- Enum codes (location) live in projects/shared/game/item.h. pos_x/pos_y/pos_z are inventory-panel
-- relative coordinates (the server nudges them in-bounds); pos_z is the 1..N draw layer, retained but
-- unused while the item is equipped. Timestamps are UTC epoch ms.
CREATE TABLE player_items (
	guid          INTEGER PRIMARY KEY,
	account_id    INTEGER NOT NULL REFERENCES accounts(id)   ON DELETE CASCADE,
	character_id  INTEGER          REFERENCES characters(id) ON DELETE CASCADE, -- NULL = account storage
	item_id       INTEGER NOT NULL,               -- world.db items(id); cross-db, validated at load (no FK)
	quantity      INTEGER NOT NULL DEFAULT 1,
	location      INTEGER NOT NULL DEFAULT 0,      -- item_location enum: 0 inventory, 1 equipped, 2 storage
	pos_x         INTEGER NOT NULL DEFAULT 0,      -- inventory-panel relative, nudged in-bounds
	pos_y         INTEGER NOT NULL DEFAULT 0,
	pos_z         INTEGER NOT NULL DEFAULT 1,      -- 1..N draw layer (unused while equipped)
	obtained_when INTEGER NOT NULL,                -- UTC epoch ms
	last_updated  INTEGER NOT NULL                 -- UTC epoch ms
);
CREATE INDEX idx_player_items_character ON player_items(character_id);
CREATE INDEX idx_player_items_account ON player_items(account_id);
