-- release: 0.0.1-alpha
-- world.db schema v29: the UNIFIED localization table - one home for every server-authored display string,
-- replacing the per-system item_localization + effect_localization tables. It is a flat key -> text store:
-- every row is keyed by a dotted, fully-qualified name '<identifier>.<entity>.<field>' - the IDENTIFIER is
-- the content kind ('item', 'effect', 'archetype', 'map', ...), the ENTITY the row's raw internal name
-- (dagger, heal, warrior, aresden), the FIELD which text of it ('name', 'description'). Internal names are
-- snake_case (no dots), so the key parses unambiguously and there is NO separate field column/enum: a new
-- text kind is just a new field token, a new content kind a new namespace - neither needs a schema change.
-- The internal names the wire already carries raw are the entity segment, so once the client cache lands it
-- builds a key and does one lookup, falling back to the raw internal name when a key is missing. Nothing on
-- the wire changes; the client still shows names RAW until then. Authoring home + future cache source, NEVER
-- resolved server-side onto the wire. (Design: docs/decisions.md "Localization splits by ORIGIN".)
CREATE TABLE localization (
	key          TEXT NOT NULL,    -- '<identifier>.<entity>.<field>', e.g. 'item.dagger.name' / 'effect.heal.description'
	locale       TEXT NOT NULL,    -- 'enUS', ...
	text         TEXT NOT NULL,
	date_updated INTEGER NOT NULL, -- UTC epoch ms
	PRIMARY KEY (key, locale)
);

-- migrate the existing item strings: key = 'item.' || item_name || '.' || field-token, mapping the old field
-- code (0 = name, 1 = description) to its token.
INSERT INTO localization (key, locale, text, date_updated)
SELECT 'item.' || i.item_name || '.' || (CASE il.field WHEN 0 THEN 'name' WHEN 1 THEN 'description' ELSE 'field' || il.field END),
       il.locale, il.text, il.date_updated
FROM item_localization il JOIN items i ON i.id = il.item_id;

-- migrate the existing effect strings: key = 'effect.' || effect_name || '.description' (effect_localization
-- stored the description as its only field).
INSERT INTO localization (key, locale, text, date_updated)
SELECT 'effect.' || e.effect_name || '.description', el.locale, el.text, el.date_updated
FROM effect_localization el JOIN item_effects e ON e.id = el.effect_id;

-- seed the archetype display names. These mirror the archetype_presets codes (0028); the client shows the raw
-- internal name today and will resolve these once the cache delivers this table.
INSERT INTO localization (key, locale, text, date_updated) VALUES
	('archetype.warrior.name',    'enUS', 'Warrior',    strftime('%s', 'now') * 1000),
	('archetype.mage.name',       'enUS', 'Mage',       strftime('%s', 'now') * 1000),
	('archetype.archer.name',     'enUS', 'Archer',     strftime('%s', 'now') * 1000),
	('archetype.support.name',    'enUS', 'Support',    strftime('%s', 'now') * 1000),
	('archetype.battlemage.name', 'enUS', 'Battlemage', strftime('%s', 'now') * 1000);

-- retire the per-system tables now that their content lives in the unified table.
DROP TABLE item_localization;
DROP TABLE effect_localization;
