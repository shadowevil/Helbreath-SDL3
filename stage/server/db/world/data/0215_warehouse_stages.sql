-- release: 0.4.5-alpha
-- content sha256: 2f9057bb2b7cb4b618006eff5786d16de3df6b84770df312f39031a2139b8037
-- HB-0896: the warehouse. Howard (creature 55) keeps the stacks; a Warehouse offering (kind 10) opens the two storage tabs:
--   Character (tab 1, this character's own) and Shared (tab 2, the account's). The schema pass adds warehouse_stages, the
--   warehouse_stage columns on hb_player accounts / characters, and widens npc_offerings.kind to 1..10; this file seeds them.
-- warehouse_stages: per tab, stage 0 is the base size (50 slots, no cost) and stages 1-6 each ADD 25 slots (slots is what a stage adds, not a running total), bought in order
--   for gold (items.id 1): 5,000 / 10,000 / 20,000 / 40,000 / 80,000 / 160,000. The slot counts and prices are PLACEHOLDERS the
--   user will tune (as live rows, or with a new migration once shipped). Ids are explicit: tab * 100 + stage.
-- npc_offerings 4115: Howard's Warehouse offering (kind 10, no typed reference), after his talk offering 3800 (sort_order 0).
--   Id measured free on 2026-11-08 (the highest offering id is 4114). The button's label is the client's lang key
--   npc.offering.warehouse (as the other functional offerings), not a world localization row.
-- New magic values: npc_offerings.kind 10 = warehouse; warehouse_stages.tab 1 = character, 2 = shared.
-- Re-running converges: each row is a plain insert guarded by its key, so a row tuned in place is never overwritten.
INSERT INTO `warehouse_stages` (`id`, `tab`, `stage`, `slots`, `cost_item_id`, `cost_quantity`)
SELECT `id`, `tab`, `stage`, `slots`, `cost_item_id`, `cost_quantity` FROM (VALUES
		ROW(101, 1, 0, 50, NULL, NULL),
		ROW(102, 1, 1, 25, 1, 5000),
		ROW(103, 1, 2, 25, 1, 10000),
		ROW(104, 1, 3, 25, 1, 20000),
		ROW(105, 1, 4, 25, 1, 40000),
		ROW(106, 1, 5, 25, 1, 80000),
		ROW(107, 1, 6, 25, 1, 160000),
		ROW(201, 2, 0, 50, NULL, NULL),
		ROW(202, 2, 1, 25, 1, 5000),
		ROW(203, 2, 2, 25, 1, 10000),
		ROW(204, 2, 3, 25, 1, 20000),
		ROW(205, 2, 4, 25, 1, 40000),
		ROW(206, 2, 5, 25, 1, 80000),
		ROW(207, 2, 6, 25, 1, 160000)
) AS `new` (`id`, `tab`, `stage`, `slots`, `cost_item_id`, `cost_quantity`)
WHERE NOT EXISTS (SELECT 1 FROM `warehouse_stages` AS `o` WHERE `o`.`id` <=> `new`.`id` OR (`o`.`tab` <=> `new`.`tab` AND `o`.`stage` <=> `new`.`stage`));
INSERT INTO `npc_offerings` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order`)
SELECT `id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order` FROM (VALUES
		ROW(4115, 55, 10, NULL, NULL, NULL, NULL, 1)
) AS `new` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `profession_id`, `sort_order`)
WHERE NOT EXISTS (SELECT 1 FROM `npc_offerings` AS `o` WHERE `o`.`id` <=> `new`.`id` OR (`o`.`creature_id` <=> `new`.`creature_id` AND `o`.`kind` <=> `new`.`kind`));
