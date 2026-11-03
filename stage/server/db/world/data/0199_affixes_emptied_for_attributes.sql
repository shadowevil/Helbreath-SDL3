-- release: 0.4.5-alpha
-- phase: before_schema
-- HB-0840 design review #2: affixes gains attribute_id, NOT NULL with no default (and version). Schemata adds such a
--   column only to a table with no rows (differ.h SchemaOperation::needs_empty_table), so the rows go first, here, as 0196
--   did; 0200, after the schema pass, states every affix and store entry again at its live id. Dropping affixes' name_key,
--   affix_kind, item_classes and color_id is destructive (the DEV-only --allow-destructive-schema boot, user-approved).
-- Data only. Carried copies (affix_id on hb_player and hb_gamedata rows) carry no key and are untouched; 0200 re-seeds their
--   ids before the server's null_dead_affix_ids runs. The item_effects rows stay. On a new schema this is recorded without
--   running.

DELETE FROM `affix_store_entries`;
DELETE FROM `affixes`;
