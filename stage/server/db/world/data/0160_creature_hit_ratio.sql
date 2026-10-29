-- release: 0.4.5-alpha
-- HB-0770 (combat stats): the new creatures.hit_ratio is the 1999 NPC.cfg HR (the column after DR) of each creature's twin,
--   so a creature blow rolls chance = HR / dodge x 50 as in 1999. The column defaults to 0, so every row is stated here.
-- No 1999 twin: black_cat 107 takes cat's 45, black_widow_spider 108 skeleton's 100, the knights 102 / 103 and kestra 109 the
--   town NPCs' 20; training_dummy 101 deals no damage and stays 0. dummy 7 and attack_dummy 8 take their 1999 HR of 300.
-- Ids are stated (the creatures table is keyed by id). Re-running converges (fixed values).

UPDATE `creatures` SET `hit_ratio` = 10 WHERE `id` IN (49);
UPDATE `creatures` SET `hit_ratio` = 20 WHERE `id` IN (53, 54, 55, 59, 60, 61, 62, 102, 103, 109);
UPDATE `creatures` SET `hit_ratio` = 30 WHERE `id` IN (1);
UPDATE `creatures` SET `hit_ratio` = 35 WHERE `id` IN (2);
UPDATE `creatures` SET `hit_ratio` = 40 WHERE `id` IN (4);
UPDATE `creatures` SET `hit_ratio` = 45 WHERE `id` IN (3, 107);
UPDATE `creatures` SET `hit_ratio` = 50 WHERE `id` IN (5);
UPDATE `creatures` SET `hit_ratio` = 70 WHERE `id` IN (6);
UPDATE `creatures` SET `hit_ratio` = 80 WHERE `id` IN (10);
UPDATE `creatures` SET `hit_ratio` = 90 WHERE `id` IN (9);
UPDATE `creatures` SET `hit_ratio` = 100 WHERE `id` IN (11, 12, 108);
UPDATE `creatures` SET `hit_ratio` = 150 WHERE `id` IN (13, 14);
UPDATE `creatures` SET `hit_ratio` = 170 WHERE `id` IN (15, 16);
UPDATE `creatures` SET `hit_ratio` = 180 WHERE `id` IN (17, 19, 20, 26);
UPDATE `creatures` SET `hit_ratio` = 200 WHERE `id` IN (18, 27, 28);
UPDATE `creatures` SET `hit_ratio` = 230 WHERE `id` IN (22, 23, 24, 25, 29, 33, 56, 57, 58);
UPDATE `creatures` SET `hit_ratio` = 280 WHERE `id` IN (34);
UPDATE `creatures` SET `hit_ratio` = 300 WHERE `id` IN (7, 8, 30, 31, 42, 44);
UPDATE `creatures` SET `hit_ratio` = 350 WHERE `id` IN (36);
UPDATE `creatures` SET `hit_ratio` = 400 WHERE `id` IN (41);
UPDATE `creatures` SET `hit_ratio` = 450 WHERE `id` IN (21, 32);
UPDATE `creatures` SET `hit_ratio` = 500 WHERE `id` IN (35, 37, 38, 39, 40, 43, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75,
	76, 77, 78, 80, 82, 83, 88, 89, 92, 93, 94, 95, 98, 99);
UPDATE `creatures` SET `hit_ratio` = 600 WHERE `id` IN (90, 91);
UPDATE `creatures` SET `hit_ratio` = 1000 WHERE `id` IN (45, 79, 81, 84, 85, 86, 87, 96, 97);
UPDATE `creatures` SET `hit_ratio` = 1200 WHERE `id` IN (46);
UPDATE `creatures` SET `hit_ratio` = 1300 WHERE `id` IN (47, 100);
UPDATE `creatures` SET `hit_ratio` = 1600 WHERE `id` IN (48);
UPDATE `creatures` SET `hit_ratio` = 2000 WHERE `id` IN (50, 51, 52);
UPDATE `creatures` SET `hit_ratio` = 0 WHERE `id` IN (101);
