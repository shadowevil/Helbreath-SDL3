-- release: 0.0.1-alpha
-- world.db schema v28: character-creation archetype presets. Dev-authored static content: the starting
-- stat distributions the creation screen offers (Warrior/Mage/Archer/Support/Battlemage). A preset is a
-- pure client-side convenience that pre-fills the steppers; the player may then freely edit within the
-- creation rules, and the server validates by those RULES (sum + per-stat bounds), never against a preset.
-- Editing a row here re-tunes a preset with no client rebuild. See docs/plans/progression-and-stats.md.
--
-- INVARIANT (authoring, not DB-enforced): the seven stat values in every row sum to the creation total
-- (character_stat_count * character_stat_base + character_creation_points == 7*10 + 10 == 80), and each is
-- within [character_stat_base, character_stat_base + character_creation_points] == [10, 20]. The server
-- sanity-checks this on load and skips any malformed row (logged), so a bad edit cannot ship a broken preset.
CREATE TABLE archetype_presets (
	id           INTEGER PRIMARY KEY,  -- stable code; also the wire order / display sort order
	code         TEXT NOT NULL UNIQUE, -- internal name (logs / at-a-glance): 'warrior', 'mage', ...
	lang_id      TEXT NOT NULL,        -- client lang.json key for the localized display name (client-authored UI)
	strength     INTEGER NOT NULL,
	vitality     INTEGER NOT NULL,
	dexterity    INTEGER NOT NULL,
	intelligence INTEGER NOT NULL,
	magic        INTEGER NOT NULL,
	spirit       INTEGER NOT NULL,
	agility      INTEGER NOT NULL
);

-- Columns below are in canonical stat order: strength, vitality, dexterity, intelligence, magic, spirit, agility.
INSERT INTO archetype_presets (id, code, lang_id, strength, vitality, dexterity, intelligence, magic, spirit, agility) VALUES
	(1, 'warrior',    'archetype.warrior',    16, 12, 12, 10, 10, 10, 10),
	(2, 'mage',       'archetype.mage',       10, 12, 10, 15, 13, 10, 10),
	(3, 'archer',     'archetype.archer',     10, 12, 13, 10, 10, 10, 15),
	(4, 'support',    'archetype.support',    10, 12, 10, 13, 10, 15, 10),
	(5, 'battlemage', 'archetype.battlemage', 14, 13, 10, 13, 10, 10, 10);
