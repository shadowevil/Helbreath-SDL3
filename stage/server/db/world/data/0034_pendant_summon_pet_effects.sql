-- release: 0.2.0-alpha
-- HB-0436 / HB-0437: the 30 angel pendants (items 31..60, 0033) summon a pet while worn. One item_effects row each, ids 12..41:
-- kind 6 (summon_pet), trigger_type 4 (on_equip), value_min = pet_id, value_max = tier (0-4), cooldown 0. The model's kind and
-- trigger_type checks widen to allow 6 and 4 in the same change (world_model.cpp). Id = 12 + tier * 6 + row, the same row order
-- as 0033 (Geburiel, Agiliel, Raziel, Jophiel, Raphael, Ruhiel); pet_id is provisional: Geburiel 0, Agiliel 1, Jophiel 2,
-- Raziel 3, Ruhiel 4, Raphael 5. Each pendant's effect_id1 then points at its row.
INSERT INTO `item_effects` (`id`, `effect_name`, `cooldown_ms`, `kind`, `trigger_type`, `value_min`, `value_max`) VALUES
	(12, 'summon_pet_0_t0', 0, 6, 4, 0, 0),
	(13, 'summon_pet_1_t0', 0, 6, 4, 1, 0),
	(14, 'summon_pet_3_t0', 0, 6, 4, 3, 0),
	(15, 'summon_pet_2_t0', 0, 6, 4, 2, 0),
	(16, 'summon_pet_5_t0', 0, 6, 4, 5, 0),
	(17, 'summon_pet_4_t0', 0, 6, 4, 4, 0),
	(18, 'summon_pet_0_t1', 0, 6, 4, 0, 1),
	(19, 'summon_pet_1_t1', 0, 6, 4, 1, 1),
	(20, 'summon_pet_3_t1', 0, 6, 4, 3, 1),
	(21, 'summon_pet_2_t1', 0, 6, 4, 2, 1),
	(22, 'summon_pet_5_t1', 0, 6, 4, 5, 1),
	(23, 'summon_pet_4_t1', 0, 6, 4, 4, 1),
	(24, 'summon_pet_0_t2', 0, 6, 4, 0, 2),
	(25, 'summon_pet_1_t2', 0, 6, 4, 1, 2),
	(26, 'summon_pet_3_t2', 0, 6, 4, 3, 2),
	(27, 'summon_pet_2_t2', 0, 6, 4, 2, 2),
	(28, 'summon_pet_5_t2', 0, 6, 4, 5, 2),
	(29, 'summon_pet_4_t2', 0, 6, 4, 4, 2),
	(30, 'summon_pet_0_t3', 0, 6, 4, 0, 3),
	(31, 'summon_pet_1_t3', 0, 6, 4, 1, 3),
	(32, 'summon_pet_3_t3', 0, 6, 4, 3, 3),
	(33, 'summon_pet_2_t3', 0, 6, 4, 2, 3),
	(34, 'summon_pet_5_t3', 0, 6, 4, 5, 3),
	(35, 'summon_pet_4_t3', 0, 6, 4, 4, 3),
	(36, 'summon_pet_0_t4', 0, 6, 4, 0, 4),
	(37, 'summon_pet_1_t4', 0, 6, 4, 1, 4),
	(38, 'summon_pet_3_t4', 0, 6, 4, 3, 4),
	(39, 'summon_pet_2_t4', 0, 6, 4, 2, 4),
	(40, 'summon_pet_5_t4', 0, 6, 4, 5, 4),
	(41, 'summon_pet_4_t4', 0, 6, 4, 4, 4);
UPDATE `items` SET `effect_id1` = 12 WHERE `id` = 31;
UPDATE `items` SET `effect_id1` = 13 WHERE `id` = 32;
UPDATE `items` SET `effect_id1` = 14 WHERE `id` = 33;
UPDATE `items` SET `effect_id1` = 15 WHERE `id` = 34;
UPDATE `items` SET `effect_id1` = 16 WHERE `id` = 35;
UPDATE `items` SET `effect_id1` = 17 WHERE `id` = 36;
UPDATE `items` SET `effect_id1` = 18 WHERE `id` = 37;
UPDATE `items` SET `effect_id1` = 19 WHERE `id` = 38;
UPDATE `items` SET `effect_id1` = 20 WHERE `id` = 39;
UPDATE `items` SET `effect_id1` = 21 WHERE `id` = 40;
UPDATE `items` SET `effect_id1` = 22 WHERE `id` = 41;
UPDATE `items` SET `effect_id1` = 23 WHERE `id` = 42;
UPDATE `items` SET `effect_id1` = 24 WHERE `id` = 43;
UPDATE `items` SET `effect_id1` = 25 WHERE `id` = 44;
UPDATE `items` SET `effect_id1` = 26 WHERE `id` = 45;
UPDATE `items` SET `effect_id1` = 27 WHERE `id` = 46;
UPDATE `items` SET `effect_id1` = 28 WHERE `id` = 47;
UPDATE `items` SET `effect_id1` = 29 WHERE `id` = 48;
UPDATE `items` SET `effect_id1` = 30 WHERE `id` = 49;
UPDATE `items` SET `effect_id1` = 31 WHERE `id` = 50;
UPDATE `items` SET `effect_id1` = 32 WHERE `id` = 51;
UPDATE `items` SET `effect_id1` = 33 WHERE `id` = 52;
UPDATE `items` SET `effect_id1` = 34 WHERE `id` = 53;
UPDATE `items` SET `effect_id1` = 35 WHERE `id` = 54;
UPDATE `items` SET `effect_id1` = 36 WHERE `id` = 55;
UPDATE `items` SET `effect_id1` = 37 WHERE `id` = 56;
UPDATE `items` SET `effect_id1` = 38 WHERE `id` = 57;
UPDATE `items` SET `effect_id1` = 39 WHERE `id` = 58;
UPDATE `items` SET `effect_id1` = 40 WHERE `id` = 59;
UPDATE `items` SET `effect_id1` = 41 WHERE `id` = 60;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('effect.summon_pet.description', 'enUS', 'While worn, a guardian angel follows at your side.');
