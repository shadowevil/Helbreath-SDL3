-- release: 0.0.1-alpha
-- world.db schema v26: item use-effects - the effect catalog, its localized templates, and the
-- per-item effect columns. Static content (the gameplay DEFINITION of what an item does on use).
-- Enum codes (effect_trigger, item_effect, effect_text_field) live in projects/shared/game/item.h -
-- the single source of truth shared by client and server. Mirrors the items / item_localization pair
-- from 0023: a catalog table plus a tall localization table, authored here and delivered to the
-- client by the future cache system - NEVER resolved server-side onto the wire.

-- Effect catalog: one row per distinct effect. id is a STABLE code mirrored by the item_effect enum
-- (never renumbered - the DB and the wire store the int). The COOLDOWN lives on the effect, not the
-- item, so the same effect shared by a potion and a ring shares one cooldown.
CREATE TABLE item_effects (
	id          INTEGER PRIMARY KEY,          -- item_effect enum; stable, never renumbered
	effect_name TEXT NOT NULL,                -- canonical internal name (at-a-glance / logs)
	cooldown_ms INTEGER NOT NULL DEFAULT 0    -- min ms between two activations of THIS effect (0 = none)
);

-- Localized effect text, tall: one row per (effect, field, locale). field 0 = description template.
-- The template may embed {v1}/{v2} value-injection keys the client fills from the item's effect values
-- (the effect is generic; the item supplies the numbers). Authoring home + future cache source; NOT
-- resolved server-side onto the wire.
CREATE TABLE effect_localization (
	id           INTEGER PRIMARY KEY,
	effect_id    INTEGER NOT NULL REFERENCES item_effects(id) ON DELETE CASCADE,
	field        INTEGER NOT NULL,            -- effect_text_field enum: 0 = description template
	locale       TEXT NOT NULL,               -- 'enUS', ...
	text         TEXT NOT NULL,
	date_updated INTEGER NOT NULL,            -- UTC epoch ms
	UNIQUE(effect_id, field, locale)
);

-- Per-item effect wiring. The TRIGGER stays on the item (the same effect can fire differently per
-- item); the two value fields feed the effect's {v1}/{v2}; max_usage is how many activations one unit
-- survives before it is destroyed (a stack loses one; a single is deleted). All default to "no effect"
-- so every existing item (Dagger, Wooden Shield) keeps its current behaviour.
ALTER TABLE items ADD COLUMN effect_id     INTEGER NOT NULL DEFAULT 0; -- item_effect enum (0 = none)
ALTER TABLE items ADD COLUMN effect_value1 INTEGER NOT NULL DEFAULT 0; -- feeds the effect's {v1}
ALTER TABLE items ADD COLUMN effect_value2 INTEGER NOT NULL DEFAULT 0; -- feeds the effect's {v2}
ALTER TABLE items ADD COLUMN effect_type   INTEGER NOT NULL DEFAULT 0; -- effect_trigger enum (0 = none)
ALTER TABLE items ADD COLUMN max_usage     INTEGER NOT NULL DEFAULT 0; -- activations per unit (0 = n/a)

-- First effect: heal. Rolls [effect_value1, effect_value2] inclusive and adds to HP (clamped to max),
-- streamed via the existing vitals path. cooldown 1000ms between drinks.
INSERT INTO item_effects (id, effect_name, cooldown_ms) VALUES (1, 'heal', 1000);

INSERT INTO effect_localization (effect_id, field, locale, text, date_updated) VALUES
	(1, 0, 'enUS', 'Heals the user for {v1}-{v2} health.', strftime('%s', 'now') * 1000);
