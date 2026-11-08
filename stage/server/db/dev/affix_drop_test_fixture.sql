-- hb_world DEV FIXTURE - affixed creature drops for testing. NOT A MIGRATION.
--
-- This file lives in stage/server/db/dev/, which is not a data-migration directory. hb_schema runs only
-- <assets_dir>/db/<database>/data/ (src/schema/data_migrations.h, migrations_dir), so db/dev/ is never
-- scanned, never checksummed and never recorded. It has no NNNN number and takes no `-- release:`
-- header for the same reason. Authored 2026-11-05 against sql_release 0.4.5-alpha for HB-0875 (creature
-- drops, user ruling 2026-11-05: "No items have affixes but you should add some for testing purposes").
-- It is run BY HAND; the command is at the bottom of this header.
--
-- WHY IT IS NOT A MIGRATION
-- Which items roll affixes is a design decision that has not been made, so it must not ship to every
-- environment the way an append-only migration would. Testing the drop path's affix roll only needs a few
-- common drops to carry a pool on a DEV schema, and needs them taken off again afterwards.
--
-- WHAT IT DOES
-- Points items.affix_store_id (HB-0840: the pool a copy rolls from when it drops or is made) at the two
-- existing stores (0190_item_affixes.sql), so slimes and orcs (slime_common, orc_common in
-- 0209_creature_drop_lists.sql) drop affixed copies. The existing stores fit, so no test store is made:
--   store 1 weapon_common (sharp, ancient, poisonous, critical, agile, strong, accuracy)
--     5  hatchet        slime_common, orc_common
--     3  short_sword    orc_common
--    61  rapier         slime_common, orc_common
--   store 2 armor_common (strong, evasion, absorption)
--     8  wooden_shield  slime_common, orc_common
--    80  leather_shield orc_common
--    81  targe_shield   orc_common
-- dagger (2) and long_sword (4) already roll from store 1 (0190) and stay as they are, so slimes and orcs
-- already drop those affixed; chestplate (51) rolls from store 2. A ring or necklace cannot take a store: the
-- model's ck_items_affix_store_class admits only a non-stacking weapon or armour piece that is not neck gear,
-- and gold_ring / magic_necklace are jewellery (item_type 9), so none is listed here.
--
-- Each UPDATE is keyed on id, item_name and affix_store_id IS NULL: it never overwrites a pool someone set
-- since, and a second run changes no row (RE-RUNNABLE). An unexpected item fails the model's CHECK and
-- mysql.exe stops with its name.
--
-- TAKES EFFECT at the world server's next content reload of the items group (/reload) or its next start
-- (the dev pair is the PM's to restart). A copy already in a bag keeps the affixes it has.
--
-- REVERT (run by hand, same command with this block uncommented in a scratch copy):
--   UPDATE `items` SET `affix_store_id` = NULL WHERE `id` IN (3, 5, 61) AND `affix_store_id` = 1;
--   UPDATE `items` SET `affix_store_id` = NULL WHERE `id` IN (8, 80, 81) AND `affix_store_id` = 2;
-- (items.affix_store_id is a nullable foreign key to affix_stores, so "no pool" is NULL, never 0.)
--
-- HOW TO RUN IT (from the repo root):
--   python src/tools/scripts/db_schemas.py --allow-write --schema hb_world --input-file stage/server/db/dev/affix_drop_test_fixture.sql

UPDATE `items` SET `affix_store_id` = 1 WHERE `id` = 5 AND `item_name` = 'hatchet' AND `affix_store_id` IS NULL;
UPDATE `items` SET `affix_store_id` = 1 WHERE `id` = 3 AND `item_name` = 'short_sword' AND `affix_store_id` IS NULL;
UPDATE `items` SET `affix_store_id` = 1 WHERE `id` = 61 AND `item_name` = 'rapier' AND `affix_store_id` IS NULL;
UPDATE `items` SET `affix_store_id` = 2 WHERE `id` = 8 AND `item_name` = 'wooden_shield' AND `affix_store_id` IS NULL;
UPDATE `items` SET `affix_store_id` = 2 WHERE `id` = 80 AND `item_name` = 'leather_shield' AND `affix_store_id` IS NULL;
UPDATE `items` SET `affix_store_id` = 2 WHERE `id` = 81 AND `item_name` = 'targe_shield' AND `affix_store_id` IS NULL;
