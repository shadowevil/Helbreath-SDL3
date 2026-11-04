-- release: 0.4.5-alpha
-- phase: before_schema
-- HB-0840 G.10: affixes gains name_key, NOT NULL with no default (the attribute every version shares). Schemata adds such a
--   column only to a table with no rows (differ.h SchemaOperation::needs_empty_table), so the rows go first, here, as 0007
--   did for gameobjects; 0197, after the schema pass, states every affix again at its live id, with its store entries.
-- Data only. Store entries go first (affix_store_entries.affix_id CASCADEs anyway). Carried copies (affix_id on hb_player and
--   hb_gamedata rows) carry no key, so they are untouched; their ids are re-seeded by 0197 before the server's
--   null_dead_affix_ids runs. The item_effects rows stay: 0197 rewrites them in place. On a new schema this is recorded
--   without running.

DELETE FROM `affix_store_entries`;
DELETE FROM `affixes`;
