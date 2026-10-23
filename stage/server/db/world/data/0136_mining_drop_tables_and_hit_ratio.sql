-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (PENDING: the world content changes the hash; a later no-op migration states it, as 0133 -> 0134 did)
-- Mining drops: every landed strike yields one item, priced by weight (branch dev-31-ore-types, user-approved 2026-10-22).
-- weight = 48000 / value, so each item pays the same gold on average per drop. DATA only:
--   1. items.value: the 30 gems by rank Crude 1000, Chipped 2000, plain 4000, Flawless 8000, Perfect 16000
--      (rank = (id - 157) MOD 5, the 0121 order), and Mithril Ore (193) 600.
--   2. hit ratio (user-approved 2026-10-22): the harvest roll (10% at required_skill to 100% at +50) times this drop chance, 30% at the requirement to 80% at 400; T5 flat 50%; effective 3% at a new tier to 80% at 400.
--      Rules 1033-1035, 1037, 1039-1056 get 300 / 800 permille (requirement / max); 1036 (T5, required_skill 400) gets 500 / 500.
--   3. Twenty drop tables (ids 9-28, rolls 1, qty 1-1, never always_drops; entry ids 28-177), weights = 48000 / value:
--      coal 960, iron 480, bronze 300, silver 240, gold 160, crystal 160, mithril 80, a crude gem 48.
--      9  mining_t1_rock: coal, iron.
--      10-15 mining_t2_<colour>_rock: coal, iron, silver, gold, crystal + that colour's crude gem 48.
--      16-21 mining_t3_<colour>_rock: the T2 set + bronze.   22-27 mining_t4_<colour>_rock: the T3 set + mithril.
--      Colour order Ruby, Emerald, Diamond, Topaz, Sapphire, Amethyst; the Diamond table holds all six crude gems at 8 each.
--      28 mining_t5_rock: crystal 160 + all six crude gems at 48 each.
--   4. Rules point at their table: 1037 -> 9; 1039-1044 -> 10-15; 1045-1050 -> 16-21; 1051-1056 -> 22-27; 1036 -> 28;
--      the uncoloured 1033 / 1034 / 1035 (not spawned) -> the Diamond table of T2 / T3 / T4 (12, 18, 24).
--      The tinted T5 rocks 1057-1062 were deleted by 0122, so nothing points at them.
--   5. The old tables 1-7 (0121 / 0122) and their entries stay; no rule points at them any more.
-- Re-running converges: values and rules are guarded or keyed UPDATEs, tables and entries upsert by id.

UPDATE `items` SET `value` = 1000 << ((`id` - 157) MOD 5) WHERE `id` BETWEEN 157 AND 186 AND `item_sub_type` = 34;
UPDATE `items` SET `value` = 600 WHERE `id` = 193;

INSERT INTO `drop_tables` (`id`, `name`, `rolls`) VALUES
	(9, 'mining_t1_rock', 1),
	(10, 'mining_t2_ruby_rock', 1),
	(11, 'mining_t2_emerald_rock', 1),
	(12, 'mining_t2_diamond_rock', 1),
	(13, 'mining_t2_topaz_rock', 1),
	(14, 'mining_t2_sapphire_rock', 1),
	(15, 'mining_t2_amethyst_rock', 1),
	(16, 'mining_t3_ruby_rock', 1),
	(17, 'mining_t3_emerald_rock', 1),
	(18, 'mining_t3_diamond_rock', 1),
	(19, 'mining_t3_topaz_rock', 1),
	(20, 'mining_t3_sapphire_rock', 1),
	(21, 'mining_t3_amethyst_rock', 1),
	(22, 'mining_t4_ruby_rock', 1),
	(23, 'mining_t4_emerald_rock', 1),
	(24, 'mining_t4_diamond_rock', 1),
	(25, 'mining_t4_topaz_rock', 1),
	(26, 'mining_t4_sapphire_rock', 1),
	(27, 'mining_t4_amethyst_rock', 1),
	(28, 'mining_t5_rock', 1)
AS n ON DUPLICATE KEY UPDATE `name` = n.`name`, `rolls` = n.`rolls`;

INSERT INTO `drop_table_entries` (`id`, `drop_table_id`, `item_id`, `always_drops`, `weight`, `qty_min`, `qty_max`) VALUES
	(28, 9, 187, 0, 960, 1, 1),
	(29, 9, 189, 0, 480, 1, 1),
	(30, 10, 187, 0, 960, 1, 1),
	(31, 10, 189, 0, 480, 1, 1),
	(32, 10, 188, 0, 240, 1, 1),
	(33, 10, 190, 0, 160, 1, 1),
	(34, 10, 191, 0, 160, 1, 1),
	(35, 10, 157, 0, 48, 1, 1),
	(36, 11, 187, 0, 960, 1, 1),
	(37, 11, 189, 0, 480, 1, 1),
	(38, 11, 188, 0, 240, 1, 1),
	(39, 11, 190, 0, 160, 1, 1),
	(40, 11, 191, 0, 160, 1, 1),
	(41, 11, 162, 0, 48, 1, 1),
	(42, 12, 187, 0, 960, 1, 1),
	(43, 12, 189, 0, 480, 1, 1),
	(44, 12, 188, 0, 240, 1, 1),
	(45, 12, 190, 0, 160, 1, 1),
	(46, 12, 191, 0, 160, 1, 1),
	(47, 12, 157, 0, 8, 1, 1),
	(48, 12, 162, 0, 8, 1, 1),
	(49, 12, 167, 0, 8, 1, 1),
	(50, 12, 172, 0, 8, 1, 1),
	(51, 12, 177, 0, 8, 1, 1),
	(52, 12, 182, 0, 8, 1, 1),
	(53, 13, 187, 0, 960, 1, 1),
	(54, 13, 189, 0, 480, 1, 1),
	(55, 13, 188, 0, 240, 1, 1),
	(56, 13, 190, 0, 160, 1, 1),
	(57, 13, 191, 0, 160, 1, 1),
	(58, 13, 172, 0, 48, 1, 1),
	(59, 14, 187, 0, 960, 1, 1),
	(60, 14, 189, 0, 480, 1, 1),
	(61, 14, 188, 0, 240, 1, 1),
	(62, 14, 190, 0, 160, 1, 1),
	(63, 14, 191, 0, 160, 1, 1),
	(64, 14, 177, 0, 48, 1, 1),
	(65, 15, 187, 0, 960, 1, 1),
	(66, 15, 189, 0, 480, 1, 1),
	(67, 15, 188, 0, 240, 1, 1),
	(68, 15, 190, 0, 160, 1, 1),
	(69, 15, 191, 0, 160, 1, 1),
	(70, 15, 182, 0, 48, 1, 1),
	(71, 16, 187, 0, 960, 1, 1),
	(72, 16, 189, 0, 480, 1, 1),
	(73, 16, 188, 0, 240, 1, 1),
	(74, 16, 190, 0, 160, 1, 1),
	(75, 16, 191, 0, 160, 1, 1),
	(76, 16, 192, 0, 300, 1, 1),
	(77, 16, 157, 0, 48, 1, 1),
	(78, 17, 187, 0, 960, 1, 1),
	(79, 17, 189, 0, 480, 1, 1),
	(80, 17, 188, 0, 240, 1, 1),
	(81, 17, 190, 0, 160, 1, 1),
	(82, 17, 191, 0, 160, 1, 1),
	(83, 17, 192, 0, 300, 1, 1),
	(84, 17, 162, 0, 48, 1, 1),
	(85, 18, 187, 0, 960, 1, 1),
	(86, 18, 189, 0, 480, 1, 1),
	(87, 18, 188, 0, 240, 1, 1),
	(88, 18, 190, 0, 160, 1, 1),
	(89, 18, 191, 0, 160, 1, 1),
	(90, 18, 192, 0, 300, 1, 1),
	(91, 18, 157, 0, 8, 1, 1),
	(92, 18, 162, 0, 8, 1, 1),
	(93, 18, 167, 0, 8, 1, 1),
	(94, 18, 172, 0, 8, 1, 1),
	(95, 18, 177, 0, 8, 1, 1),
	(96, 18, 182, 0, 8, 1, 1),
	(97, 19, 187, 0, 960, 1, 1),
	(98, 19, 189, 0, 480, 1, 1),
	(99, 19, 188, 0, 240, 1, 1),
	(100, 19, 190, 0, 160, 1, 1),
	(101, 19, 191, 0, 160, 1, 1),
	(102, 19, 192, 0, 300, 1, 1),
	(103, 19, 172, 0, 48, 1, 1),
	(104, 20, 187, 0, 960, 1, 1),
	(105, 20, 189, 0, 480, 1, 1),
	(106, 20, 188, 0, 240, 1, 1),
	(107, 20, 190, 0, 160, 1, 1),
	(108, 20, 191, 0, 160, 1, 1),
	(109, 20, 192, 0, 300, 1, 1),
	(110, 20, 177, 0, 48, 1, 1),
	(111, 21, 187, 0, 960, 1, 1),
	(112, 21, 189, 0, 480, 1, 1),
	(113, 21, 188, 0, 240, 1, 1),
	(114, 21, 190, 0, 160, 1, 1),
	(115, 21, 191, 0, 160, 1, 1),
	(116, 21, 192, 0, 300, 1, 1),
	(117, 21, 182, 0, 48, 1, 1),
	(118, 22, 187, 0, 960, 1, 1),
	(119, 22, 189, 0, 480, 1, 1),
	(120, 22, 188, 0, 240, 1, 1),
	(121, 22, 190, 0, 160, 1, 1),
	(122, 22, 191, 0, 160, 1, 1),
	(123, 22, 192, 0, 300, 1, 1),
	(124, 22, 193, 0, 80, 1, 1),
	(125, 22, 157, 0, 48, 1, 1),
	(126, 23, 187, 0, 960, 1, 1),
	(127, 23, 189, 0, 480, 1, 1),
	(128, 23, 188, 0, 240, 1, 1),
	(129, 23, 190, 0, 160, 1, 1),
	(130, 23, 191, 0, 160, 1, 1),
	(131, 23, 192, 0, 300, 1, 1),
	(132, 23, 193, 0, 80, 1, 1),
	(133, 23, 162, 0, 48, 1, 1),
	(134, 24, 187, 0, 960, 1, 1),
	(135, 24, 189, 0, 480, 1, 1),
	(136, 24, 188, 0, 240, 1, 1),
	(137, 24, 190, 0, 160, 1, 1),
	(138, 24, 191, 0, 160, 1, 1),
	(139, 24, 192, 0, 300, 1, 1),
	(140, 24, 193, 0, 80, 1, 1),
	(141, 24, 157, 0, 8, 1, 1),
	(142, 24, 162, 0, 8, 1, 1),
	(143, 24, 167, 0, 8, 1, 1),
	(144, 24, 172, 0, 8, 1, 1),
	(145, 24, 177, 0, 8, 1, 1),
	(146, 24, 182, 0, 8, 1, 1),
	(147, 25, 187, 0, 960, 1, 1),
	(148, 25, 189, 0, 480, 1, 1),
	(149, 25, 188, 0, 240, 1, 1),
	(150, 25, 190, 0, 160, 1, 1),
	(151, 25, 191, 0, 160, 1, 1),
	(152, 25, 192, 0, 300, 1, 1),
	(153, 25, 193, 0, 80, 1, 1),
	(154, 25, 172, 0, 48, 1, 1),
	(155, 26, 187, 0, 960, 1, 1),
	(156, 26, 189, 0, 480, 1, 1),
	(157, 26, 188, 0, 240, 1, 1),
	(158, 26, 190, 0, 160, 1, 1),
	(159, 26, 191, 0, 160, 1, 1),
	(160, 26, 192, 0, 300, 1, 1),
	(161, 26, 193, 0, 80, 1, 1),
	(162, 26, 177, 0, 48, 1, 1),
	(163, 27, 187, 0, 960, 1, 1),
	(164, 27, 189, 0, 480, 1, 1),
	(165, 27, 188, 0, 240, 1, 1),
	(166, 27, 190, 0, 160, 1, 1),
	(167, 27, 191, 0, 160, 1, 1),
	(168, 27, 192, 0, 300, 1, 1),
	(169, 27, 193, 0, 80, 1, 1),
	(170, 27, 182, 0, 48, 1, 1),
	(171, 28, 191, 0, 160, 1, 1),
	(172, 28, 157, 0, 48, 1, 1),
	(173, 28, 162, 0, 48, 1, 1),
	(174, 28, 167, 0, 48, 1, 1),
	(175, 28, 172, 0, 48, 1, 1),
	(176, 28, 177, 0, 48, 1, 1),
	(177, 28, 182, 0, 48, 1, 1)
AS n ON DUPLICATE KEY UPDATE `drop_table_id` = n.`drop_table_id`, `item_id` = n.`item_id`, `always_drops` = n.`always_drops`, `weight` = n.`weight`, `qty_min` = n.`qty_min`, `qty_max` = n.`qty_max`;

UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1033;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1034;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1035;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1037;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1039;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1040;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1041;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1042;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1043;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1044;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1045;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1046;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1047;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1048;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1049;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1050;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1051;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1052;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1053;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1054;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1055;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 300, `drop_chance_at_max_permille` = 800 WHERE `gameobject_id` = 1056;
UPDATE `gameobject_resource_rules` SET `drop_chance_at_requirement_permille` = 500, `drop_chance_at_max_permille` = 500 WHERE `gameobject_id` = 1036;

UPDATE `gameobject_resource_rules` SET `drop_table_id` = 9 WHERE `gameobject_id` = 1037;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 28 WHERE `gameobject_id` = 1036;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 12 WHERE `gameobject_id` = 1033;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 18 WHERE `gameobject_id` = 1034;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 24 WHERE `gameobject_id` = 1035;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 10 WHERE `gameobject_id` = 1039;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 11 WHERE `gameobject_id` = 1040;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 12 WHERE `gameobject_id` = 1041;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 13 WHERE `gameobject_id` = 1042;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 14 WHERE `gameobject_id` = 1043;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 15 WHERE `gameobject_id` = 1044;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 16 WHERE `gameobject_id` = 1045;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 17 WHERE `gameobject_id` = 1046;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 18 WHERE `gameobject_id` = 1047;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 19 WHERE `gameobject_id` = 1048;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 20 WHERE `gameobject_id` = 1049;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 21 WHERE `gameobject_id` = 1050;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 22 WHERE `gameobject_id` = 1051;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 23 WHERE `gameobject_id` = 1052;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 24 WHERE `gameobject_id` = 1053;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 25 WHERE `gameobject_id` = 1054;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 26 WHERE `gameobject_id` = 1055;
UPDATE `gameobject_resource_rules` SET `drop_table_id` = 27 WHERE `gameobject_id` = 1056;
