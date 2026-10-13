-- release: 0.3.0-alpha
-- HB-0490: masteries.top_step_cost, the units the step from mastery 99 to 100 costs on the shared cubed gain curve
-- (skills plan sect. 7.8, user 2026-10-13). Seeded from the gain type: attack 10000, block 5000, magic cast 5000,
-- element resist 3000, poison 3000. One mastery is retuned by editing its row, never by code.
UPDATE `masteries` SET `top_step_cost` = 10000 WHERE `gain_type` = 0;
UPDATE `masteries` SET `top_step_cost` = 5000 WHERE `gain_type` IN (1, 2);
UPDATE `masteries` SET `top_step_cost` = 3000 WHERE `gain_type` IN (3, 4);
