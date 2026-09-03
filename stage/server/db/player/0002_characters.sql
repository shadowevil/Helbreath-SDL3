-- release: 0.0.1-alpha
-- player.db schema v2: characters.
-- One row per character, owned by an account. Per-character data hangs off this table
-- in sub-tables (position, future items/skills) to keep any one table from bloating;
-- RULE: every such sub-table declares
--   character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE
-- (foreign keys are enforced at open) so deleting a character cascades through
-- everything it owns in one delete.
CREATE TABLE characters (
	id INTEGER PRIMARY KEY,
	account_id INTEGER NOT NULL REFERENCES accounts(id),
	name TEXT NOT NULL UNIQUE COLLATE NOCASE,
	sex INTEGER NOT NULL,
	skin INTEGER NOT NULL,
	hair_style INTEGER NOT NULL,
	hair_color INTEGER NOT NULL,
	underwear_color INTEGER NOT NULL,
	strength INTEGER NOT NULL,
	vitality INTEGER NOT NULL,
	dexterity INTEGER NOT NULL,
	intelligence INTEGER NOT NULL,
	magic INTEGER NOT NULL,
	charisma INTEGER NOT NULL,
	level INTEGER NOT NULL DEFAULT 1,
	created_at INTEGER NOT NULL
);
CREATE INDEX idx_characters_account ON characters(account_id);
