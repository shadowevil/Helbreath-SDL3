-- release: 0.1.0-alpha
-- player.db schema v12: a character's spell book. Which spells a character knows is per-character LIVE
-- state, so by the three-database rule it belongs here and not beside the spell catalog in world.db
-- (design/decisions/server-data.md; the catalog itself is world.db migration 0055).
--
-- This table is the SINGLE SOURCE OF TRUTH for a character's book: nothing else is consulted and
-- nothing is cached ahead of it. The 1999 equivalent was m_cMagicMastery[100], a fixed-width byte array
-- indexed by the magic number, and it is deliberately not reproduced - it wasted a hundred bytes per
-- character for a handful of spells and welded the store to the numbering (design/plans/spells.md 4.13).
--
-- Follows the per-character sub-table convention from 0002_characters.sql: character_id cascades, so
-- deleting a character takes its book with it.
CREATE TABLE character_spells (
	id                  INTEGER PRIMARY KEY,      -- surrogate id. Plain INTEGER PRIMARY KEY is SQLite's
	                                              -- rowid alias and already auto-assigns; AUTOINCREMENT
	                                              -- would only add a shadow sequence table to guarantee
	                                              -- ids are never REUSED, which nothing here needs.
	account_id          INTEGER NOT NULL REFERENCES accounts(id)   ON DELETE CASCADE,
	character_id        INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
	internal_spell_name TEXT NOT NULL             -- world.db spells(spell_name); a CROSS-DATABASE
		CHECK (internal_spell_name = lower(internal_spell_name)),
	-- IDENTITY IS (character_id, internal_spell_name). account_id is a checked convenience - it makes
	-- account-wide queries cheap and lets a mismatch against characters.account_id be caught - and it is
	-- NEVER part of identity: a character's book is the character's, not the account's.
	UNIQUE (character_id, internal_spell_name)
);
CREATE INDEX idx_character_spells_account ON character_spells(account_id);

-- Two rules the reading code must honour, recorded here because the schema cannot express either:
--
--   internal_spell_name references world.db, which is a separate file, so it is NOT a foreign key -
--   the same situation as player_items.item_id and character_position.map_name. It is validated in
--   server code at world entry and on every map change (spells.md 4.14).
--
--   That sweep DELETES ONLY FOR NON-EXISTENCE - a row naming a spell no longer in the catalog. It must
--   never delete because a REQUIREMENT is unmet: learning is permanent, and losing the INT for a spell
--   disables it, it does not unlearn it (spells.md 4.17). Castability is derived at cast time as
--   `learned AND character.intelligence >= spells.required_int` and is never stored, because a stored
--   flag is wrong the instant a stat moves through equipment. Conflating the two would destroy a
--   43,000-gold purchase the moment a player swapped a ring.
--
-- Deliberately NO seed data. player.db holds what players own; its eleven prior migrations carry not a
-- single row between them, and the dev grant that makes Blizzard testable is a one-off write against
-- the live dev database, not a permanent line in an append-only migration (see the report accompanying
-- this change, and spells.md sect. 5 phase 3).
