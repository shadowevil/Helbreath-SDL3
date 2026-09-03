-- release: 0.0.1-alpha
-- world.db schema v23: base item definitions + their localized text.
-- Static content - the gameplay DEFINITION of every item. `display_id` points at the CLIENT display
-- catalog (assets/client/data/items.json); the server never validates it (it is visual only) - an
-- unknown display_id is the client's problem, which draws a pink 8x8 placeholder in its place.
-- Gameplay stats (damage, weight, value, durability, requirements) are deliberately deferred and will
-- hang off this table later. Enum codes (equip_position, material_type, item_type, item_sub_type) live
-- in projects/shared/game/item.h - the single source of truth shared by client and server.
CREATE TABLE items (
	id             INTEGER PRIMARY KEY,
	item_name      TEXT NOT NULL,              -- canonical internal name (at-a-glance / logs)
	display_id     INTEGER NOT NULL,           -- client display-catalog reference (visual only)
	equip_position INTEGER NOT NULL DEFAULT 0, -- equip_position enum (0 = none); the worn slot
	material_type  INTEGER NOT NULL DEFAULT 0, -- material_type enum
	item_type      INTEGER NOT NULL DEFAULT 0, -- item_type enum
	item_sub_type  INTEGER NOT NULL DEFAULT 0, -- item_sub_type enum
	is_equippable  INTEGER NOT NULL DEFAULT 0, -- bool: gates equip_position
	max_stack      INTEGER NOT NULL DEFAULT 1  -- 1 = no stacking; N = stack to N; -1 = unlimited
);

-- Localized item text, tall: one row per (item, field, locale). field 0 = name, 1 = description.
CREATE TABLE item_localization (
	id           INTEGER PRIMARY KEY,
	item_id      INTEGER NOT NULL REFERENCES items(id) ON DELETE CASCADE,
	field        INTEGER NOT NULL,             -- item_text_field enum: 0 = name, 1 = description
	locale       TEXT NOT NULL,                -- 'enUS', ...
	text         TEXT NOT NULL,
	date_updated INTEGER NOT NULL,             -- UTC epoch ms
	UNIQUE(item_id, field, locale)
);

-- First item: the Dagger. display_id 1 = the 'dirk' model; a one-handed (right_hand = 8) metal weapon,
-- sub-type dagger, equippable, non-stacking, unisex (the display carries both sex views).
INSERT INTO items (id, item_name, display_id, equip_position, material_type, item_type, item_sub_type, is_equippable, max_stack)
VALUES (1, 'dagger', 1, 8, 1, 1, 1, 1, 1);

INSERT INTO item_localization (item_id, field, locale, text, date_updated) VALUES
	(1, 0, 'enUS', 'Dagger', strftime('%s', 'now') * 1000),
	(1, 1, 'enUS', 'A small light double sided blade wieldable by anyone.', strftime('%s', 'now') * 1000);
