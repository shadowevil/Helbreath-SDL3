-- release: 0.4.0-alpha
-- content sha256: e142f4b3d36a12b7f0a6cef968c3196c02209476cd2017758213a80feb4dbd3d
-- content sha256 (name form): 7687469a4a1e892107d102bdbc24d5c2af701535b200cae016ee2470921f8cf7
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0716 (user, 2026-10-21: "Use the 1999 prices as the fish values, with the guesses for sardines, walleye and tench,
-- and seed the drop table from them."): the data half of HB-0715, the fishing profession.
--   1. items.value of the ten raw fish (ids 136-145), which all held 2: the 1999 Item2.cfg price where one exists
--      (crucian carp 200, gray mullet 500, salmon 800, red carp 1200, blue sea bream 2000, red sea bream 2000,
--      golden carp 3000), a guess for sardines 300, walleye 650 and tench 1000. Cooked fish keep their values.
--   2. drop_tables 8 'fishing' (rolls 1) with one drop_table_entries row per fish (ids 18-27), weight = 600000 / value
--      (rounded), quantity 1-1, never always-dropping, so the dearer the fish the rarer the catch. The fishing code
--      derives difficulty from the value at run time; no column is added.
-- Re-running converges: the UPDATEs state the value and the rows upsert by key.

-- 1. the raw fish values
UPDATE `items` SET `value` = 650 WHERE `id` = 136;
UPDATE `items` SET `value` = 200 WHERE `id` = 137;
UPDATE `items` SET `value` = 300 WHERE `id` = 138;
UPDATE `items` SET `value` = 1200 WHERE `id` = 139;
UPDATE `items` SET `value` = 1000 WHERE `id` = 140;
UPDATE `items` SET `value` = 3000 WHERE `id` = 141;
UPDATE `items` SET `value` = 2000 WHERE `id` = 142;
UPDATE `items` SET `value` = 800 WHERE `id` = 143;
UPDATE `items` SET `value` = 2000 WHERE `id` = 144;
UPDATE `items` SET `value` = 500 WHERE `id` = 145;

-- 2. the fishing drop table
INSERT INTO `drop_tables` (`id`, `name`, `rolls`) VALUES
	(8, 'fishing', 1)
AS n ON DUPLICATE KEY UPDATE `name` = n.`name`, `rolls` = n.`rolls`;

INSERT INTO `drop_table_entries` (`id`, `drop_table_id`, `item_id`, `always_drops`, `weight`, `qty_min`, `qty_max`) VALUES
	(18, 8, 137, 0, 3000, 1, 1),
	(19, 8, 138, 0, 2000, 1, 1),
	(20, 8, 145, 0, 1200, 1, 1),
	(21, 8, 136, 0, 923, 1, 1),
	(22, 8, 143, 0, 750, 1, 1),
	(23, 8, 140, 0, 600, 1, 1),
	(24, 8, 139, 0, 500, 1, 1),
	(25, 8, 142, 0, 300, 1, 1),
	(26, 8, 144, 0, 300, 1, 1),
	(27, 8, 141, 0, 200, 1, 1)
AS n ON DUPLICATE KEY UPDATE `drop_table_id` = n.`drop_table_id`, `item_id` = n.`item_id`, `always_drops` = n.`always_drops`, `weight` = n.`weight`, `qty_min` = n.`qty_min`, `qty_max` = n.`qty_max`;
